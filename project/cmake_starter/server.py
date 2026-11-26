# Python web server that links embedded C code to the web dashboard
import asyncio
import json
import re
import socket
from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.staticfiles import StaticFiles
import uvicorn

app = FastAPI()

# UDP config for C background daemon
UDP_IP = "127.0.0.1"
UDP_PORT = 12345
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.setblocking(False)

# Keep track of connected browser tabs
active_connections = set()


@app.websocket("/ws")
async def websocket_endpoint(websocket: WebSocket):
    await websocket.accept()
    active_connections.add(websocket)
    try:
        while True:
            data = await websocket.receive_text()
            command = json.loads(data)
            cmd_type = command.get("command")

            if cmd_type == "speed":
                cmd_str = f"speed {command['value']}"
                sock.sendto(cmd_str.encode(), (UDP_IP, UDP_PORT))
            elif cmd_type == "reset":
                sock.sendto(b"reset", (UDP_IP, UDP_PORT))
            elif cmd_type == "fault_toggle":
                cmd_str = "fault on" if command.get("enabled") else "fault off"
                sock.sendto(cmd_str.encode(), (UDP_IP, UDP_PORT))
    except WebSocketDisconnect:
        active_connections.discard(websocket)


async def udp_poller():
    pattern = re.compile(
        r"Accel X:\s*(-?\d+),\s*Accel Y:\s*(-?\d+),\s*"
        r"VibRMS:\s*(-?\d+(?:\.\d+)?),\s*MicRMS:\s*(-?\d+(?:\.\d+)?),\s*MicWarn:\s*(\d+),\s*"
        r"Voltage:\s*(-?\d+(?:\.\d+)?),\s*Current \(mA\):\s*(-?\d+(?:\.\d+)?),\s*"
        r"Temp:\s*(-?\d+(?:\.\d+)?),\s*RPM:\s*(-?\d+),\s*Speed:\s*(-?\d+),\s*Fault:\s*(\d+)"
    )

    while True:
        sock.sendto(b"?", (UDP_IP, UDP_PORT))
        await asyncio.sleep(0.1)  # 10 Hz polling rate

        try:
            data, _ = sock.recvfrom(1024)
            text = data.decode("utf-8").strip()
            match = pattern.search(text)

            if match:
                fault_code = int(match.group(11))
                payload = {
                    "accel_x": int(match.group(1)),
                    "accel_y": int(match.group(2)),
                    "vib_rms": float(match.group(3)),
                    "mic_rms": float(match.group(4)),
                    "mic_warning": int(match.group(5)) == 1,
                    "voltage_v": float(match.group(6)),
                    "current_ma": float(match.group(7)),
                    "temp_c": float(match.group(8)),
                    "rpm": int(match.group(9)),
                    "speed": int(match.group(10)),
                    "fault_code": fault_code,
                    "fault": fault_code > 0,
                }

                for connection in list(active_connections):
                    await connection.send_json(payload)

        except BlockingIOError:
            pass  # No UDP packet arrived yet
        except Exception as e:
            print(f"Polling error: {e}")


@app.on_event("startup")
async def startup_event():
    asyncio.create_task(udp_poller())


app.mount("/", StaticFiles(directory="website", html=True), name="website")

if __name__ == "__main__":
    print("Starting web bridge on http://0.0.0.0:8080")
    uvicorn.run(app, host="0.0.0.0", port=8080)