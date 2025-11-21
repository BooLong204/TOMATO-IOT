import cv2
import json
import paho.mqtt.client as mqtt
from ultralytics import YOLO
import ssl
import threading
import time
import base64
from flask import Flask
from flask_socketio import SocketIO

# ================== CẤU HÌNH ==================
MODEL_PATH    = r"D:/tomato/best.pt"
# [QUAN TRỌNG] Hãy kiểm tra kỹ IP này. Copy link này dán vào trình duyệt xem có lên hình không?
CAM_SOURCE    = "http://192.168.1.50:81/stream" 
CONF_THRESH   = 0.60
MAX_AREA_FRAC = 0.25
FRAME_SKIP    = 3  

MQTT_INTERVAL = 86400
MQTT_BROKER = "1561a194af06490ab8eb9f2eca10dee7.s1.eu.hivemq.cloud"
MQTT_PORT   = 8883
MQTT_TOPIC  = "tomato/detection"
MQTT_CONFIG = "tomato/config"
MQTT_USER   = "xuanvu"
MQTT_PASS   = "Xuanvu1502@@@"
# =================================================

app = Flask(__name__)
app.config['SECRET_KEY'] = 'secret!'

# Sử dụng threading để tương thích tốt với OpenCV
socketio = SocketIO(app, cors_allowed_origins="*", async_mode='threading')

# Biến chia sẻ
last_mqtt_time = 0

# ================== MQTT ==================
def on_connect(client, userdata, flags, rc):
    if rc == 0:
        print("✅ MQTT connected thành công")
        client.subscribe(MQTT_CONFIG)
    else:
        print(f"❌ MQTT connect lỗi, mã: {rc}")

def on_message(client, userdata, msg):
    global MQTT_INTERVAL
    try:
        payload = json.loads(msg.payload.decode())
        if "interval" in payload:
            MQTT_INTERVAL = int(payload["interval"])
            print(f"⚙️ Đã cập nhật MQTT_INTERVAL = {MQTT_INTERVAL}")
    except Exception as e:
        print("❌ Lỗi config:", e)

mqtt_client = mqtt.Client()
mqtt_client.username_pw_set(MQTT_USER, MQTT_PASS)
mqtt_client.tls_set(cert_reqs=ssl.CERT_NONE, tls_version=ssl.PROTOCOL_TLS)
mqtt_client.tls_insecure_set(True)
mqtt_client.on_connect = on_connect
mqtt_client.on_message = on_message

try:
    mqtt_client.connect(MQTT_BROKER, MQTT_PORT, 60)
    mqtt_client.loop_start()
except Exception as e:
    print(f"⚠️ Không thể kết nối MQTT: {e}")

# ================== AI PROCESS ==================
model = YOLO(MODEL_PATH)

def ai_stream_process():
    global last_mqtt_time, MQTT_INTERVAL
    
    print(f"📷 Đang thử kết nối camera tại: {CAM_SOURCE}")
    cap = cv2.VideoCapture(CAM_SOURCE)
    
    # Đợi một chút để camera khởi động
    time.sleep(2.0)

    if not cap.isOpened():
        print(f"❌ LỖI: Không thể mở luồng video từ {CAM_SOURCE}")
        print("   -> Kiểm tra lại IP Camera.")
        print("   -> Kiểm tra xem ESP32-CAM có đang bật không.")
    else:
        print("🚀 Đã kết nối Camera thành công!")
    
    frame_count = 0
    last_detections = [] 
    current_counts = {"Good": 0, "Bad": 0, "Unripe": 0}

    while True:
        ret, frame = cap.read()
        
        if not ret:
            print("⚠️ Mất tín hiệu camera (Frame empty)... Đang thử kết nối lại...")
            cap.release()
            time.sleep(2) # Đợi 2 giây trước khi thử lại
            cap = cv2.VideoCapture(CAM_SOURCE)
            continue

        frame_count += 1
        
        # --- 1. Xử lý AI (Frame Skipping) ---
        if frame_count % FRAME_SKIP == 0:
            # Resize nhỏ để tăng tốc độ xử lý (tùy chọn)
            # frame = cv2.resize(frame, (640, 480)) 
            
            results = model.predict(source=frame, conf=CONF_THRESH, verbose=False)
            
            detections = []
            temp_counts = {"Good": 0, "Bad": 0, "Unripe": 0}
            
            h, w = frame.shape[:2]
            area = float(h * w)

            for box in results[0].boxes:
                c_id = int(box.cls[0])
                conf = float(box.conf[0])
                lbl  = model.names.get(c_id, f"_{c_id}")
                x1, y1, x2, y2 = map(int, box.xyxy[0].tolist())
                
                # Lọc diện tích
                if (x2-x1)*(y2-y1) > MAX_AREA_FRAC * area: continue
                
                if lbl in temp_counts: temp_counts[lbl] += 1
                
                detections.append({
                    "label": lbl,
                    "score": round(conf, 2),
                    "bbox": [x1, y1, x2 - x1, y2 - y1]
                })
            
            last_detections = detections
            current_counts = temp_counts

        # --- 2. Gửi MQTT ---
        now = time.time()
        if (now - last_mqtt_time) >= MQTT_INTERVAL:
            total = sum(current_counts.values())
            data = {"total": total, "details": current_counts}
            mqtt_client.publish(MQTT_TOPIC, json.dumps(data), qos=1)
            print(f"📡 MQTT Sent: {data}")
            last_mqtt_time = now

        # --- 3. Gửi Video Socket ---
        try:
            # Nén ảnh JPEG chất lượng 60% để truyền nhanh
            _, buffer = cv2.imencode('.jpg', frame, [cv2.IMWRITE_JPEG_QUALITY, 60])
            b64_img = base64.b64encode(buffer).decode('utf-8')
            
            socketio.emit('video_frame', {
                'image': b64_img,
                'detections': last_detections
            })
        except Exception as e:
            print(f"❌ Lỗi khi gửi socket: {e}")
        
        # In log để biết code vẫn đang chạy
        if frame_count % 50 == 0: 
            print(f"✅ Đang xử lý frame thứ {frame_count}...")
            
        # Nghỉ cực ngắn để nhường CPU cho Flask xử lý request
        time.sleep(0.01)

# Khởi động luồng AI
# Lưu ý: Đặt daemon=True để khi tắt chương trình chính thì luồng này cũng tắt theo
ai_thread = threading.Thread(target=ai_stream_process, daemon=True)
ai_thread.start()

@app.route('/')
def index():
    return "Tomato AI Server is Running! <br> Open your Dashboard (web.html) to view."

if __name__ == "__main__":
    print("🔥 Server khởi động tại http://0.0.0.0:5000")
    # allow_unsafe_werkzeug=True là cần thiết cho môi trường Dev hiện tại
    socketio.run(app, host="0.0.0.0", port=5000, allow_unsafe_werkzeug=True)