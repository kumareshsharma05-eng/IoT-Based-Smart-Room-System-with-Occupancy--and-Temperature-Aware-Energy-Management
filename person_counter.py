"""
Smart room person counter (pretrained model, no training needed).

Reads the ESP32-CAM MJPEG stream, counts people with a pretrained YOLOv8n
(COCO "person" class), and serves:
  http://<this-pc>:5000/        live annotated view + count
  http://<this-pc>:5000/video   annotated MJPEG stream
  http://<this-pc>:5000/count   JSON for the main ESP32 / dashboard

Install:   pip install ultralytics opencv-python flask
Run:       python person_counter.py --stream http://<cam-ip>/stream
The first run downloads yolov8n.pt (about 6 MB) automatically.
"""

import argparse
import threading
import time
from collections import deque
from statistics import median

import cv2
from flask import Flask, Response, jsonify
from ultralytics import YOLO

parser = argparse.ArgumentParser()
parser.add_argument("--stream", required=True, help="e.g. http://192.168.1.50/stream")
parser.add_argument("--model", default="yolov8n.pt")
parser.add_argument("--conf", type=float, default=0.4, help="detection confidence threshold")
parser.add_argument("--interval", type=float, default=0.5, help="seconds between detections")
parser.add_argument("--port", type=int, default=5000)
args = parser.parse_args()

lock = threading.Lock()
state = {
    "frame": None,        # latest raw frame
    "jpeg": None,         # latest annotated frame as JPEG bytes
    "raw_count": 0,
    "count": 0,           # smoothed count
    "fps": 0.0,
    "last_frame_time": 0.0,
}
history = deque(maxlen=5)  # median of last 5 detections removes flicker


def reader():
    """Keep reading the camera so the newest frame is always available."""
    while True:
        cap = cv2.VideoCapture(args.stream)
        if not cap.isOpened():
            print("Cannot open stream, retrying in 2 s...")
            time.sleep(2)
            continue
        print("Stream connected")
        while True:
            ok, frame = cap.read()
            if not ok:
                print("Stream lost, reconnecting...")
                break
            with lock:
                state["frame"] = frame
                state["last_frame_time"] = time.time()
        cap.release()
        time.sleep(1)


def detector():
    model = YOLO(args.model)
    while True:
        with lock:
            frame = None if state["frame"] is None else state["frame"].copy()
        if frame is None:
            time.sleep(0.2)
            continue

        t0 = time.time()
        result = model.predict(frame, classes=[0], conf=args.conf, imgsz=640, verbose=False)[0]
        boxes = result.boxes
        n = len(boxes)

        for b in boxes:
            x1, y1, x2, y2 = map(int, b.xyxy[0])
            cv2.rectangle(frame, (x1, y1), (x2, y2), (0, 200, 0), 2)
            cv2.putText(frame, f"{float(b.conf[0]):.2f}", (x1, max(15, y1 - 5)),
                        cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 200, 0), 1)

        history.append(n)
        smooth = int(round(median(history)))
        cv2.putText(frame, f"People: {smooth}", (10, 30),
                    cv2.FONT_HERSHEY_SIMPLEX, 1.0, (0, 0, 255), 2)

        ok, jpg = cv2.imencode(".jpg", frame)
        dt = time.time() - t0
        with lock:
            state["raw_count"] = n
            state["count"] = smooth
            state["fps"] = round(1.0 / dt, 1) if dt > 0 else 0.0
            if ok:
                state["jpeg"] = jpg.tobytes()

        time.sleep(max(0.0, args.interval - dt))


app = Flask(__name__)

PAGE = """<!doctype html><title>Smart room</title>
<body style="font-family:sans-serif;margin:16px">
<h3>Smart room: live view</h3>
<img src="/video" style="max-width:100%;border-radius:8px">
<p id="info">waiting...</p>
<script>
setInterval(async () => {
  try {
    const d = await (await fetch('/count')).json();
    document.getElementById('info').textContent =
      'People: ' + d.count + '   |   camera ' + (d.online ? 'online' : 'OFFLINE') + '   |   ' + d.fps + ' detections/s';
  } catch (e) {}
}, 1000);
</script></body>"""


@app.route("/")
def index():
    return PAGE


@app.route("/count")
def count():
    with lock:
        online = (time.time() - state["last_frame_time"]) < 5
        return jsonify(count=state["count"], raw=state["raw_count"],
                       online=online, fps=state["fps"], time=int(time.time()))


@app.route("/video")
def video():
    def gen():
        while True:
            with lock:
                jpg = state["jpeg"]
            if jpg:
                yield (b"--frame\r\nContent-Type: image/jpeg\r\n\r\n" + jpg + b"\r\n")
            time.sleep(0.1)
    return Response(gen(), mimetype="multipart/x-mixed-replace; boundary=frame")


if __name__ == "__main__":
    threading.Thread(target=reader, daemon=True).start()
    threading.Thread(target=detector, daemon=True).start()
    print(f"Open http://localhost:{args.port}/ in your browser")
    app.run(host="0.0.0.0", port=args.port, threaded=True)
