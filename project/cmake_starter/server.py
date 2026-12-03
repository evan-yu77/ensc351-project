#!/usr/bin/env python3
"""ENSC 351 WebSocket-to-UDP bridge & CSV telemetry logger (hardware-free)."""
import asyncio
import csv
import json
import re
import socket
from datetime import datetime
from pathlib import Path

from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.staticfiles import StaticFiles
import uvicorn

app = FastAPI()

UDP_IP = "127.0.0.1"
UDP_PORT = 12345

LOG_PATH = Path(__file__).resolve().parent / "logs" / "motor_fault_log.csv"
CSV_HEADER = [
    "time", "voltage_v", "current_ma", "temperature_c",
    "encoder_hz", "rpm", "motor_running", "duty_percent",
    "direction", "warnings"
]

# Dedicated non-blocking socket for 10 Hz telemetry polling
poll_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
poll_sock.setblocking(False)

active_connections = set()

TELEMETRY_RE = re.compile(
    r"Accel X:\s*(-?\d+),\s*Accel Y:\s*(-?\d+),\s*"
    r"VibRMS:\s*(-?\d+(?:\.\d+)?),\s*MicRMS:\s*(-?\d+(?:\.\d+)?),\s*MicWarn:\s*(\d+),\s*"
    r"Voltage:\s*(-?\d+(?:\.\d+)?),\s*Current \(mA\):\s*(-?\d+(?:\.\d+)?),\s*"
    r"Temp:\s*(-?\d+(?:\.\d+)?),\s*TempValid:\s*(\d+),\s*TempWarn:\s*(\d+),\s*"
    r"RPM:\s*(-?\d+),\s*EncHz:\s*(-?\d+(?:\.\d+)?),\s*Pulses:\s*(-?\d+),\s*"
    r"Running:\s*(\d+),\s*Speed:\s*(-?\d+),\s*Dir:\s*(forward|reverse),\s*"
    r"Cont:\s*(\d+),\s*Rem:\s*(-?\d+(?:\.\d+)?),\s*Fault:\s*(\d+)"
)


def send_udp_command(cmd_str: str) -> tuple[bool, str]:
    """Sends a command on an isolated UDP socket and returns (ok, reply_text)."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as cmd_sock:
        cmd_sock.settimeout(0.5)
        try:
            cmd_sock.sendto(cmd_str.encode("utf-8"), (UDP_IP, UDP_PORT))
            data, _ = cmd_sock.recvfrom(512)
            reply = data.decode("utf-8").strip()
            return (not reply.startswith("ERROR:")), reply
        except OSError as exc:
            return False, f"ERROR: C daemon unreachable ({exc})"


def ensure_csv_header():
    LOG_PATH.parent.mkdir(parents=True, exist_ok=True)
    if not LOG_PATH.exists():
        with LOG_PATH.open("w", newline="") as f:
            csv.writer(f).writerow(CSV_HEADER)


@app.websocket("/ws")
async def websocket_endpoint(websocket: WebSocket):
    await websocket.accept()
    active_connections.add(websocket)
    try:
        while True:
            raw = await websocket.receive_text()
            command = json.loads(raw)
            cmd_type = command.get("command")

            if cmd_type == "start":
                duty = int(command.get("duty", 70))
                direction = str(command.get("direction", "forward"))
                seconds = float(command.get("seconds", 2.0))
                ok, msg = send_udp_command(f"start {duty} {direction} {seconds:.1f}")
            elif cmd_type == "stop":
                ok, msg = send_udp_command("stop")
            elif cmd_type == "reset":
                ok, msg = send_udp_command("reset")
            elif cmd_type == "fault_toggle":
                flag = "on" if command.get("enabled", True) else "off"
                ok, msg = send_udp_command(f"fault {flag}")
            else:
                ok, msg = False, "ERROR: Unknown command"

            await websocket.send_json({
                "type": "cmd_reply",
                "ok": ok,
                "message": msg
            })
    except WebSocketDisconnect:
        active_connections.discard(websocket)


async def udp_poller():
    ensure_csv_header()
    csv_tick = 0

    while True:
        query = b"? live" if active_connections else b"? idle"
        try:
            poll_sock.sendto(query, (UDP_IP, UDP_PORT))
        except OSError:
            pass

        await asyncio.sleep(0.1)  # 10 Hz polling

        try:
            data, _ = poll_sock.recvfrom(1024)
            text = data.decode("utf-8").strip()
            match = TELEMETRY_RE.search(text)
            if not match:
                continue

            temp_valid = int(match.group(9)) == 1
            temp_warn = int(match.group(10)) == 1
            running = int(match.group(14)) == 1
            continuous = int(match.group(17)) == 1
            fault_code = int(match.group(19))

            payload = {
                "type": "telemetry",
                "accel_x": int(match.group(1)),
                "accel_y": int(match.group(2)),
                "vib_rms": float(match.group(3)),
                "mic_rms": float(match.group(4)),
                "mic_warning": int(match.group(5)) == 1,
                "voltage_v": float(match.group(6)),
                "current_ma": float(match.group(7)),
                "temp_c": float(match.group(8)) if temp_valid else None,
                "temp_warn": temp_warn,
                "rpm": int(match.group(11)),
                "encoder_hz": float(match.group(12)),
                "encoder_pulses": int(match.group(13)),
                "running": running,
                "duty": int(match.group(15)),
                "direction": match.group(16),
                "continuous": continuous,
                "remaining_s": None if continuous else float(match.group(18)),
                "fault_code": fault_code,
                "fault": fault_code > 0,
            }

            for connection in list(active_connections):
                try:
                    await connection.send_json(payload)
                except Exception:
                    active_connections.discard(connection)

            # Log CSV every 0.5 s (5 ticks)
            csv_tick += 1
            if csv_tick >= 5:
                csv_tick = 0
                warns = []
                if fault_code > 0:
                    warns.append(f"FaultCode={fault_code}")
                if temp_warn and payload["temp_c"] is not None:
                    warns.append(f"HighTemp={payload['temp_c']:.1f}C")
                if not temp_valid:
                    warns.append("TempUnavailable")
                if payload["mic_warning"]:
                    warns.append("AcousticWarning")

                row = [
                    datetime.now().isoformat(timespec="seconds"),
                    payload["voltage_v"],
                    payload["current_ma"],
                    payload["temp_c"],
                    payload["encoder_hz"],
                    payload["rpm"],
                    payload["running"],
                    payload["duty"],
                    payload["direction"],
                    "; ".join(warns),
                ]
                try:
                    with LOG_PATH.open("a", newline="") as f:
                        csv.writer(f).writerow(row)
                except OSError:
                    if running:
                        send_udp_command("stop")

        except BlockingIOError:
            pass
        except Exception as exc:
            print(f"Polling error: {exc}")


@app.on_event("startup")
async def startup_event():
    asyncio.create_task(udp_poller())


app.mount("/", StaticFiles(directory="website", html=True), name="website")

if __name__ == "__main__":
    print("Starting MFDS web bridge on http://0.0.0.0:8080")
    print(f"CSV log: {LOG_PATH}")
    uvicorn.run(app, host="0.0.0.0", port=8080)