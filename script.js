// =====================
// MQTT Web Client — matched to demo1.ino
// =====================

let mqttClient;
let selectedAlert = null; // Biến này sẽ được cập nhật bởi setAlertType
let currentMode = "MANUAL"; // default

// ============ GLOBAL STATE ============
let autoUpdate = true;
const dataPoints = { temperature: [], humidity: [], light: [], soil: [], timestamps: [] };

// Small helper to update icon/buttons/text
function applyDeviceUI(iconId, state, textId) {
  const icon = document.getElementById(iconId);
  const isOn = (String(state).toUpperCase() === "ON");
  if (icon) {
    icon.classList.toggle("on", isOn);
    icon.classList.toggle("off", !isOn);
    const parent = icon.closest(".control-item");
    if (parent) {
      const buttons = parent.querySelectorAll(".control-actions button");
      if (buttons.length >= 2) {
        buttons.forEach(btn => btn.classList.remove("active", "on", "off"));
        if (isOn) buttons[0].classList.add("active", "on");
        else      buttons[1].classList.add("active", "off");
      }
    }
  }
  if (textId) {
    const el = document.getElementById(textId);
    if (el) el.textContent = "Trạng thái: " + (isOn ? "ON" : "OFF");
  }
}

// ============ MQTT CONNECT ============
function connectMQTT() {
  const options = {
    connectTimeout: 6000,
    clientId: "webclient-" + Math.random().toString(16).substr(2, 8),
    username: "xuanvu",
    password: "Xuanvu1502@@@",
    clean: true,
    reconnectPeriod: 2000
  };

  mqttClient = mqtt.connect(
    "wss://1561a194af06490ab8eb9f2eca10dee7.s1.eu.hivemq.cloud:8884/mqtt",
    options
  );

  mqttClient.on("connect", () => {
    console.log("✅ Kết nối MQTT thành công");
    mqttClient.subscribe("MQTT_ESP32/sensors");        // JSON gộp
    mqttClient.subscribe("MQTT_ESP32/LED1/status");    // optional ack
    mqttClient.subscribe("MQTT_ESP32/FAN1/status");    // optional ack
    mqttClient.subscribe("MQTT_ESP32/PUMP1/status");   // optional ack
    mqttClient.subscribe("MQTT_ESP32/MODE/status");    // NEW
    mqttClient.subscribe("tomato/detection");          // AI detection
  });

  mqttClient.on("message", (topic, message) => {
    const raw = message.toString();
    // console.debug("📩 Nhận:", topic, raw); // Bớt log để đỡ rối

    if (topic === "MQTT_ESP32/sensors") {
      try {
        const j = JSON.parse(raw);
        const data = {
          temperature: j.temp,
          humidity:    j.humi,
          light:       j.lux,
          soilMoisture:j.soil
        };
        updateSensorData(data);

        if (j.led)  applyDeviceUI("iconLed",  j.led);
        if (j.fan)  applyDeviceUI("iconFan",  j.fan,  "fanState");
        if (j.pump) applyDeviceUI("iconPump", j.pump, "pumpState");
      } catch (e) {
        console.error("❌ JSON parse error (sensors):", e);
      }
      return;
    }

    if (topic === "MQTT_ESP32/LED1/status") {
      try { const st = JSON.parse(raw);
        if (st.status) applyDeviceUI("iconLed", st.status.toUpperCase().includes("ON") ? "ON" : "OFF");
      } catch {}
      return;
    }
    if (topic === "MQTT_ESP32/FAN1/status") {
      try { const st = JSON.parse(raw);
        if (st.status) applyDeviceUI("iconFan", st.status.toUpperCase().includes("ON") ? "ON" : "OFF", "fanState");
      } catch {}
      return;
    }
    if (topic === "MQTT_ESP32/PUMP1/status") {
      try { const st = JSON.parse(raw);
        if (st.status) applyDeviceUI("iconPump", st.status.toUpperCase().includes("ON") ? "ON" : "OFF", "pumpState");
      } catch {}
      return;
    }

    if (topic === "MQTT_ESP32/MODE/status") {
      try {
        const st = JSON.parse(raw);
        const m = String(st.mode || "").toUpperCase();
        if (m === "AUTO" || m === "MANUAL") {
          currentMode = m;
          const isAuto = (m === "AUTO");
          document.getElementById("modeStatus").textContent = isAuto ? "TỰ ĐỘNG" : "THỦ CÔNG";
          document.getElementById("btnAuto")?.classList.toggle("active", isAuto);
          document.getElementById("btnManual")?.classList.toggle("active", !isAuto);
          // Khóa nút khi AUTO
          document.querySelectorAll(".control-actions button").forEach(b => { b.disabled = isAuto; });
        }
      } catch {}
      return;
    }

    if (topic === "tomato/detection") {
      try {
        const payload = JSON.parse(raw);
        if (payload && payload.details) updateAICounts(payload.details);
      } catch (e) {
        console.warn("AI payload không phải JSON:", raw);
      }
    }
  });

  mqttClient.on("error", (err) => {
    console.error("MQTT error:", err);
    setTimeout(connectMQTT, 3000);
  });
}

// ============ SENSOR DATA ============
function updateSensorData(data) {
  const t = (data.temperature ?? "--");
  const h = (data.humidity ?? "--");
  const l = (data.light ?? "--");
  const s = (data.soilMoisture ?? "--");

  document.getElementById("temperature").textContent = t + " °C";
  document.getElementById("airHumidity").textContent = h + " %";
  document.getElementById("light").textContent       = l + " Lux";
  document.getElementById("soilHumidity").textContent= s + " %";

  if (autoUpdate && isFinite(+t) && isFinite(+h) && isFinite(+l) && isFinite(+s)) {
    dataPoints.temperature.push(+t);
    dataPoints.humidity.push(+h);
    dataPoints.light.push(+l);
    dataPoints.soil.push(+s);
    dataPoints.timestamps.push(new Date().toLocaleTimeString());

    if (dataPoints.temperature.length > 60) {
      ["temperature","humidity","light","soil","timestamps"].forEach(k => dataPoints[k].shift());
    }
    updateCharts();
  }
}

// ============ CHARTS ============
let chartTemp, chartHum, chartLight, chartSoil;

function createChart(ctxId, label, color, unit) {
  const ctx = document.getElementById(ctxId).getContext("2d");
  return new Chart(ctx, {
    type: "line",
    data: { labels: [], datasets: [{ label, data: [], borderColor: color, tension: 0.25, fill: false, pointRadius: 0, borderWidth: 2 }] },
    options: {
      responsive: true,
      animation: false,
      scales: {
        x: { title: { display: false } },
        y: { beginAtZero: true, title: { display: true, text: unit } }
      }
    }
  });
}
function initCharts() {
  chartTemp  = createChart("chartTemp",  "Nhiệt độ (°C)",         "#f44336", "°C");
  chartHum   = createChart("chartHum",   "Độ ẩm không khí (%)",   "#2196F3", "%");
  chartLight = createChart("chartLight", "Ánh sáng (Lux)",        "#FFA500", "Lux");
  chartSoil  = createChart("chartSoil",  "Độ ẩm đất (%)",         "#4CAF50", "%");
}
function updateCharts() {
  const labels = dataPoints.timestamps;
  chartTemp.data.labels = labels;  chartTemp.data.datasets[0].data  = dataPoints.temperature; chartTemp.update("none");
  chartHum.data.labels  = labels;  chartHum.data.datasets[0].data   = dataPoints.humidity;   chartHum.update("none");
  chartLight.data.labels= labels;  chartLight.data.datasets[0].data = dataPoints.light;      chartLight.update("none");
  chartSoil.data.labels = labels;  chartSoil.data.datasets[0].data  = dataPoints.soil;       chartSoil.update("none");
}

// ============ FILTER ============
function toggleAutoUpdate() {
  autoUpdate = !autoUpdate;
  document.getElementById("autoUpdate").textContent =
    autoUpdate ? "Tự động cập nhật: BẬT" : "Tự động cập nhật: TẮT";
}
function filterData() {
  const start = document.getElementById("startDate").value;
  const end   = document.getElementById("endDate").value;
  console.log("📊 Lọc dữ liệu từ", start, "đến", end);
  updateCharts(); 
}
window.toggleAutoUpdate = toggleAutoUpdate;
window.filterData = filterData;

// ============ DEVICE CONTROL ============
function publish(topic, payload){
  if (!mqttClient || !mqttClient.connected) {
    alert("MQTT chưa kết nối!");
    return;
  }
  const msg = typeof payload === "string" ? payload : JSON.stringify(payload);
  mqttClient.publish(topic, msg, { retain: false });
  console.log("📤 Gửi:", topic, msg);
}

function toggleDevice(device, state, iconId) {
  if (currentMode === "AUTO") {
    alert("Đang ở chế độ TỰ ĐỘNG. Chuyển sang THỦ CÔNG để điều khiển bằng nút.");
    return;
  }
  const upState = state.toUpperCase();
  const loState = state.toLowerCase();

  if (device === "LED1") {
    publish("MQTT_ESP32/LED1", { led: loState });
    applyDeviceUI(iconId, upState);
    return;
  }
  if (device === "FAN") {
    publish("MQTT_ESP32/FAN1", { fan: loState });
    applyDeviceUI(iconId, upState, "fanState");
    return;
  }
  if (device === "PUMP") {
    publish("MQTT_ESP32/PUMP1", { pump: loState });
    applyDeviceUI(iconId, upState, "pumpState");
    return;
  }
  publish("MQTT_ESP32/" + device, { state: loState });
  applyDeviceUI(iconId, upState);
}
window.toggleDevice = toggleDevice;

// ============ MODE ============
function setMode(mode) {
  const isAuto = (mode === "AUTO");
  document.getElementById("btnAuto").classList.toggle("active", isAuto);
  document.getElementById("btnManual").classList.toggle("active", !isAuto);
  document.getElementById("modeStatus").textContent = isAuto ? "TỰ ĐỘNG" : "THỦ CÔNG";
  currentMode = isAuto ? "AUTO" : "MANUAL";
  publish("MQTT_ESP32/MODE", { mode });
}
window.setMode = setMode;

// ============ AI ALERT LOGIC ============

function setAlertType(type) {
    const btnGood = document.getElementById('alertGood');
    const btnBad = document.getElementById('alertBad');
    const btnUnripe = document.getElementById('alertUnripe');
    let btnToActivate = null;

    if (type === 'good') btnToActivate = btnGood;
    if (type === 'bad') btnToActivate = btnBad;
    if (type === 'unripe') btnToActivate = btnUnripe;

    if (btnToActivate && btnToActivate.classList.contains('active')) {
        btnToActivate.classList.remove('active');
        selectedAlert = null;
        console.log("🔔 Đã TẮT theo dõi cảnh báo.");
    } else {
        btnGood.classList.remove('active');
        btnBad.classList.remove('active');
        btnUnripe.classList.remove('active');

        btnToActivate.classList.add('active');
        selectedAlert = type; 
        console.log("🔔 Đã BẬT theo dõi cảnh báo cho:", selectedAlert);
    }
}

function setIntervalConfig() {
    const interval = document.getElementById('intervalInput').value;
    publish("tomato/config", { interval: parseInt(interval, 10) });
    alert("Đã gửi yêu cầu cập nhật thời gian: " + interval + " giây.");
}
window.setIntervalConfig = setIntervalConfig; 

function updateAICounts(details) {
  const good = details.Good || 0;
  const bad = details.Bad || 0;
  const unripe = details.Unripe || 0;

  document.getElementById("goodCount").textContent = good;
  document.getElementById("badCount").textContent = bad;
  document.getElementById("unripeCount").textContent = unripe;

  const threshold = parseInt(document.getElementById("alertThreshold").value, 10) || 1;
  let alertActive = false;

  if (selectedAlert === "good" && good >= threshold) alertActive = true;
  if (selectedAlert === "bad" && bad >= threshold) alertActive = true;
  if (selectedAlert === "unripe" && unripe >= threshold) alertActive = true;

  const alertStatus = document.getElementById("alertStatus");
  if (alertActive) {
    alertStatus.textContent = "⚠️ Cảnh báo vượt ngưỡng!";
    alertStatus.className = "warning"; 
    publish("MQTT_ESP32/LIGHT", { light: "on" }) // Code chuẩn của bạn
  } else {
    alertStatus.textContent = "Trạng thái: Bình thường";
    alertStatus.className = "normal"; 
    publish("MQTT_ESP32/LIGHT", { light: "off" }); // Code chuẩn của bạn
  }
}

// ============ INIT & SOCKET STREAM VIDEO ============
document.addEventListener("DOMContentLoaded", () => {
  connectMQTT();
  initCharts();

  // Sự kiện click cho nút Alert
  document.getElementById('alertGood').addEventListener('click', () => setAlertType('good'));
  document.getElementById('alertBad').addEventListener('click', () => setAlertType('bad'));
  document.getElementById('alertUnripe').addEventListener('click', () => setAlertType('unripe'));

  // ==================================================
  // PHẦN MỚI: KẾT NỐI SOCKET.IO ĐỂ HIỂN THỊ VIDEO
  // ==================================================
  
  // Kết nối đến Server Python (Localhost port 5000)
  const socket = io("http://127.0.0.1:5000", {
    transports: ['websocket', 'polling']
  });

  const canvas = document.getElementById("videoCanvas");
  const ctx = canvas.getContext("2d");
  const img = new Image();
  const statusLabel = document.getElementById("streamStatus");

  // Màu khung vẽ
  const BOX_COLORS = {
    "Good": "#00FF00",   // Xanh lá
    "Bad": "#FF0000",    // Đỏ
    "Unripe": "#00FFFF"  // Cyan
  };

  socket.on("connect", () => {
    if(statusLabel) {
      statusLabel.textContent = "🟢 Live";
      statusLabel.style.backgroundColor = "rgba(46, 125, 50, 0.8)";
    }
    console.log("✅ Đã kết nối Video Stream Socket!");
  });

  socket.on("disconnect", () => {
    if(statusLabel) {
      statusLabel.textContent = "🔴 Offline";
      statusLabel.style.backgroundColor = "rgba(198, 40, 40, 0.8)";
    }
    console.warn("❌ Mất kết nối Video Stream Socket!");
  });

  socket.on("video_frame", (data) => {
    // 1. Nhận ảnh Base64
    img.src = "data:image/jpeg;base64," + data.image;

    img.onload = () => {
      // Điều chỉnh kích thước Canvas theo ảnh nhận được
      if (canvas.width !== img.width) canvas.width = img.width;
      if (canvas.height !== img.height) canvas.height = img.height;

      // 2. Vẽ ảnh lên Canvas
      ctx.drawImage(img, 0, 0);

      // 3. Vẽ các hộp (Bounding Boxes)
      if (data.detections && data.detections.length > 0) {
        data.detections.forEach(det => {
          const [x, y, w, h] = det.bbox;
          const color = BOX_COLORS[det.label] || "white";

          // Vẽ khung
          ctx.strokeStyle = color;
          ctx.lineWidth = 3;
          ctx.strokeRect(x, y, w, h);

          // Vẽ nền chữ
          ctx.fillStyle = color;
          const text = `${det.label} (${det.score})`;
          const textWidth = ctx.measureText(text).width;
          ctx.fillRect(x, y - 25, textWidth + 10, 25);

          // Vẽ chữ
          ctx.fillStyle = "black";
          ctx.font = "bold 16px Arial";
          ctx.fillText(text, x + 5, y - 7);
        });
      }
    };
  });
});