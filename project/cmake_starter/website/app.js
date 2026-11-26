const FAULT_INFO = {
    1: {
        title: "[Code 1] MOTOR STALLED (High Current, Low RPM)",
        tips: [
            "Check for physical jams or tangles on the motor shaft.",
            "Verify the encoder disk hasn't slipped off.",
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
            "Run 'i2cdetect -y 1' to verify the INA219 responds.",
            "Confirm 3.3V logic power and common ground to the INA219."
        ]
    }
};

const ctxVib = document.getElementById('vibrationChart').getContext('2d');
const vibChart = new Chart(ctxVib, {
    type: 'line',
    data: {
        labels: [],
        datasets: [
            { label: 'Accel X', borderColor: '#ff5252', data: [], tension: 0.2 },
            { label: 'Accel Y', borderColor: '#448aff', data: [], tension: 0.2 }
        ]
    },
    options: { animation: false, scales: { x: { display: false } } }
});

const ctxMotor = document.getElementById('motorChart').getContext('2d');
const motorChart = new Chart(ctxMotor, {
    type: 'line',
    data: {
        labels: [],
        datasets: [
            { label: 'Current (mA)', borderColor: '#ffeb3b', data: [], tension: 0.2 },
            { label: 'RPM', borderColor: '#69f0ae', data: [], tension: 0.2 }
        ]
    },
    options: { animation: false, scales: { x: { display: false } } }
});

const speedSlider = document.getElementById('motor-speed');
const speedVal = document.getElementById('speed-val');

const ws = new WebSocket(`ws://${window.location.hostname}:8080/ws`);

ws.onmessage = (event) => {
    const data = JSON.parse(event.data);
    const time = new Date().toLocaleTimeString();

    vibChart.data.labels.push(time);
    vibChart.data.datasets[0].data.push(data.accel_x);
    vibChart.data.datasets[1].data.push(data.accel_y);

    motorChart.data.labels.push(time);
    motorChart.data.datasets[0].data.push(data.current_ma);
    motorChart.data.datasets[1].data.push(data.rpm);

    if (vibChart.data.labels.length > 75) {
        vibChart.data.labels.shift();
        vibChart.data.datasets.forEach(ds => ds.data.shift());
        motorChart.data.labels.shift();
        motorChart.data.datasets.forEach(ds => ds.data.shift());
    }

    vibChart.update();
    motorChart.update();

    document.getElementById('val-voltage').textContent = data.voltage_v.toFixed(2);
    document.getElementById('val-temp').textContent = data.temp_c.toFixed(1);
    document.getElementById('val-vib').textContent = data.vib_rms.toFixed(1);
    document.getElementById('val-mic').textContent = data.mic_rms.toFixed(0);

    const micBadge = document.getElementById('mic-badge');
    if (data.mic_warning) {
        micBadge.textContent = "ABNORMAL NOISE";
        micBadge.style.color = "#ff5252";
    } else {
        micBadge.textContent = "NORMAL";
        micBadge.style.color = "#69f0ae";
    }

    const faultIndicator = document.getElementById('fault-indicator');
    const faultTips = document.getElementById('fault-tips');

    if (data.fault && FAULT_INFO[data.fault_code]) {
        const info = FAULT_INFO[data.fault_code];
        faultIndicator.textContent = `FAULT DETECTED: ${info.title}`;
        faultIndicator.classList.add('fault-active');

        faultTips.innerHTML =
            `<strong>Debugging Tips:</strong><ul style="margin: 6px 0 0 18px; padding: 0;">` +
            info.tips.map(tip => `<li>${tip}</li>`).join('') +
            `</ul>`;
        faultTips.style.display = 'block';

        speedSlider.value = 0;
        speedVal.innerText = 0;
    } else {
        faultIndicator.textContent = "SYSTEM NORMAL";
        faultIndicator.classList.remove('fault-active');
        faultTips.style.display = 'none';
    }
};

speedSlider.addEventListener('input', (e) => {
    speedVal.innerText = e.target.value;
    ws.send(JSON.stringify({ command: 'speed', value: parseInt(e.target.value, 10) }));
});

document.getElementById('reset-btn').addEventListener('click', () => {
    ws.send(JSON.stringify({ command: 'reset' }));
});

document.getElementById('fault-toggle').addEventListener('change', (e) => {
    ws.send(JSON.stringify({ command: 'fault_toggle', enabled: e.target.checked }));
});