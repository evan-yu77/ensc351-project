const $ = id => document.getElementById(id);

const FAULT_INFO = {
    1: {
        title: "[Code 1] MOTOR STALLED (High Current, Low RPM)",
        tips: [
            "Check for physical jams or tangles on the motor shaft.",
            "Verify the encoder disk and C1 signal wire on gpiochip0 line 7.",
            "PWM duty cycle may be too low for the current load."
        ]
    },
    2: {
        title: "[Code 2] OVERCURRENT SPIKE (>= 1000 mA)",
        tips: [
            "DANGER: Check for exposed wires shorting at AO1/AO2.",
            "Inspect the TB6612FNG driver for overheating.",
            "Verify the INA219 shunt resistor is 0.1 ohms."
        ]
    },
    3: {
        title: "[Code 3] SEVERE VIBRATION / IMBALANCE (RMS > 55)",
        tips: [
            "Check if motor mount screws have vibrated loose.",
            "Verify the rotor is centered on the shaft.",
            "Ensure the accelerometer is taped down securely."
        ]
    },
    4: {
        title: "[Code 4] LOW SUPPLY VOLTAGE (< 2.5 V)",
        tips: [
            "Check battery pack charge or external power supply.",
            "Verify INA219 VIN+ and VIN- are firmly connected in series.",
            "Check for loose common ground connections."
        ]
    },
    5: {
        title: "[Code 5] OVERTEMPERATURE OR MISSING TEMP SENSOR (>= 70 °C)",
        tips: [
            "Let the motor and driver cool down before restarting.",
            "Check /sys/bus/w1/devices/ to verify the 1-Wire probe is detected.",
            "Confirm the 4.7k pull-up resistor and 3.3V wiring on the temp probe."
        ]
    },
    6: {
        title: "[Code 6] I2C SENSOR READ FAILURE (INA219)",
        tips: [
            "Check SDA/SCL wiring on /dev/i2c-1 (address 0x40).",
            "Run 'i2cdetect -y -r 1' to verify the INA219 responds.",
            "Confirm 3.3V logic power and common ground to the INA219."
        ]
    }
};

const hist = [];
const currentSamples = [];
const eventLog = [];
let tickCount = 0;
let lastFaultCode = 0;
let lastMicWarning = false;

function logEvent(msg) {
    const stamp = new Date().toLocaleTimeString('en-GB', { hour12: false });
    eventLog.push(`${stamp}  ${msg}`);
    if (eventLog.length > 15) eventLog.shift();
    $('events').textContent = eventLog.slice().reverse().join('\n');
}

function smoothCurrent(value) {
    if (value === null || !Number.isFinite(Number(value))) {
        currentSamples.length = 0;
        return null;
    }
    currentSamples.push(Number(value));
    if (currentSamples.length > 5) currentSamples.shift();
    return currentSamples.reduce((a, b) => a + b, 0) / currentSamples.length;
}

function drawChart() {
    for (const [id, key, scale] of [['currentLine', 'current_ma', 1000], ['voltageLine', 'voltage_v', 6]]) {
        const pts = hist.map((p, i) => {
            const v = p[key];
            if (v === null) return '';
            const x = (i * 660) / 119;
            const y = 190 - (Math.min(Math.max(v, 0), scale) / scale) * 180;
            return `${x.toFixed(1)},${y.toFixed(1)}`;
        }).join(' ');
        $(id).setAttribute('points', pts);
    }
}

const ws = new WebSocket(`ws://${window.location.hostname}:8080/ws`);

ws.onopen = () => {
    $('connection').textContent = '● LIVE';
    $('connection').style.color = '#4de1b1';
    logEvent('Connected to BeagleY-AI C HAL daemon');
};

ws.onclose = () => {
    $('connection').textContent = '● OFFLINE';
    $('connection').style.color = '#ff8888';
    logEvent('WebSocket disconnected');
};

ws.onmessage = (event) => {
    const d = JSON.parse(event.data);

    if (d.type === 'cmd_reply') {
        if (!d.ok) {
            $('error').textContent = d.message;
        } else {
            $('error').textContent = '';
        }
        logEvent(d.message.replace(/^(OK|ERROR):\s*/, ''));
        return;
    }

    const smoothedCurrent = smoothCurrent(d.current_ma);

    $('voltage').textContent = d.voltage_v.toFixed(2);
    $('current').textContent = smoothedCurrent === null ? '—' : smoothedCurrent.toFixed(0);
    $('temperature').textContent = d.temp_c === null ? '—' : d.temp_c.toFixed(1);
    $('rpm').textContent = d.rpm;
    $('rpm-note').textContent = `Encoder pulses: ${d.encoder_pulses} · ${d.encoder_hz.toFixed(1)} Hz`;

    const stateEl = $('motor-state');
    if (d.fault && FAULT_INFO[d.fault_code]) {
        stateEl.textContent = `⚠ FAULT LATCHED · ${FAULT_INFO[d.fault_code].title}`;
        stateEl.classList.add('fault');
    } else if (d.running) {
        const remText = d.continuous ? 'CONTINUOUS' : `${d.remaining_s.toFixed(1)}s remaining`;
        stateEl.textContent = `● RUNNING ${d.direction.toUpperCase()} · ${d.duty}% · ${remText}`;
        stateEl.classList.remove('fault');
    } else {
        stateEl.textContent = '■ MOTOR STOPPED';
        stateEl.classList.remove('fault');
    }

    const vibFault = d.fault_code === 3 || d.vib_rms > 55;
    $('vib-rms').textContent = d.vib_rms.toFixed(1);
    $('vib-state').textContent = vibFault ? '⚠ EXCESSIVE VIBRATION' : '● NORMAL';
    $('vib-state').style.color = vibFault ? '#ff7777' : '#5de2c1';

    $('mic-rms').textContent = d.mic_rms.toFixed(0);
    $('mic-bar').style.width = `${Math.min(100, (d.mic_rms / 6000) * 100)}%`;
    $('mic-bar').style.background = d.mic_warning ? '#ff676e' : '#51dbc0';
    if (d.mic_rms < 25) {
        $('mic-state').textContent = 'NO USABLE SIGNAL';
        $('mic-state').style.color = '#ffbd75';
    } else if (d.mic_warning) {
        $('mic-state').textContent = '⚠ ABNORMAL NOISE';
        $('mic-state').style.color = '#ff676e';
    } else {
        $('mic-state').textContent = d.running ? '● MONITORING' : '● READY';
        $('mic-state').style.color = '#51dbc0';
    }

    const warnings = [];
    if (d.fault && FAULT_INFO[d.fault_code]) {
        const info = FAULT_INFO[d.fault_code];
        warnings.push(info.title);
        info.tips.forEach(tip => warnings.push(`Tip: ${tip}`));
    }
    if (d.temp_c === null) warnings.push('Temperature sensor unavailable');
    else if (d.temp_warn && d.temp_c < 70) warnings.push(`High motor temperature: ${d.temp_c.toFixed(1)} °C`);
    if (d.mic_warning) warnings.push('ABNORMAL MOTOR NOISE: acoustic intensity exceeds 4000 RMS');

    const alertsEl = $('alerts');
    alertsEl.innerHTML = '';
    if (warnings.length === 0) {
        const li = document.createElement('li');
        li.className = 'ok';
        li.textContent = 'All monitored readings within configured limits';
        alertsEl.append(li);
    } else {
        warnings.forEach(text => {
            const li = document.createElement('li');
            li.textContent = text;
            alertsEl.append(li);
        });
    }

    if (d.fault_code !== lastFaultCode) {
        if (d.fault_code > 0 && FAULT_INFO[d.fault_code]) {
            logEvent(`SAFETY STOP: ${FAULT_INFO[d.fault_code].title}`);
        } else if (lastFaultCode > 0) {
            logEvent('Fault cleared; system ready');
        }
        lastFaultCode = d.fault_code;
    }
    if (d.mic_warning !== lastMicWarning) {
        logEvent(d.mic_warning ? 'ACOUSTIC WARNING: unusually loud motor noise' : 'Acoustic level returned to normal');
        lastMicWarning = d.mic_warning;
    }

    if (++tickCount >= 5) {
        tickCount = 0;
        hist.push({ current_ma: smoothedCurrent, voltage_v: d.voltage_v });
        if (hist.length > 120) hist.shift();
        drawChart();
    }
};

const dutySlider = $('duty');
dutySlider.addEventListener('input', () => {
    $('dutyLabel').textContent = `${dutySlider.value}%`;
});

$('start').addEventListener('click', () => {
    $('error').textContent = '';
    ws.send(JSON.stringify({
        command: 'start',
        duty: Number(dutySlider.value),
        direction: $('direction').value,
        seconds: Number($('seconds').value)
    }));
});

$('continuous').addEventListener('click', () => {
    $('error').textContent = '';
    ws.send(JSON.stringify({
        command: 'start',
        duty: Number(dutySlider.value),
        direction: $('direction').value,
        seconds: 0
    }));
});

$('stop').addEventListener('click', () => {
    $('error').textContent = '';
    ws.send(JSON.stringify({ command: 'stop' }));
});

$('reset-btn').addEventListener('click', () => {
    $('error').textContent = '';
    ws.send(JSON.stringify({ command: 'reset' }));
});

$('fault-toggle').addEventListener('change', (e) => {
    ws.send(JSON.stringify({ command: 'fault_toggle', enabled: e.target.checked }));
});