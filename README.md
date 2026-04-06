An IoT-based computer vision system utilizing ESP32-CAM to detect and classify
tomato maturity stages in real-time, optimized for low-cost, resource-constrained
edge hardware.
-Dataset Curating & Engineering: Processed and managed a comprehensive dataset
of approximately 10,000 images using Roboflow, accurately annotating data into 3
distinct classes (Good, Unripe, Bad) to ensure robust model training and feature
extraction.
-Model Training & Evaluation: Developed and trained a YOLO object detection
model using Python (tomatov2.py). Analyzed training metrics to refine the model,
achieving an mAP50 of 0,953
-Hardware Deployment: Programmed firmware for the ESP32-CAM utilizing C++ to
capture and stream real-time video data, successfully deploying the optimized AI
model into a practical garden environment.
