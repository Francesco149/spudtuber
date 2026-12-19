# What came from where

`src/track` is a C reimplementation of the face landmarker of **MediaPipe** (Copyright The MediaPipe Authors, Apache
License 2.0, https://github.com/google-ai-edge/mediapipe, read at commit e9957c0b). No MediaPipe code is compiled in.

- `assets/face.spud` holds the weights of Google's `face_landmarker.task` (float16: BlazeFace short range,
  Face Mesh V2 with irises, Blendshape V2), published under the Apache License 2.0. `tools/track/convert.py` only
  changes the container: the weights are the original float16 values. The canonical face and its pose weights come
  from `geometry_pipeline_metadata_landmarks.binarypb` in the same bundle.
- `face_track.c` follows these sources, step by step:
  `tasks/cc/vision/face_landmarker/{face_landmarker_graph,face_landmarks_detector_graph,tensors_to_face_landmarks_graph,face_blendshapes_graph}.cc`,
  `tasks/cc/vision/face_detector/face_detector_graph.cc`,
  `tasks/cc/vision/face_geometry/libs/{geometry_pipeline,procrustes_solver}.cc`,
  `calculators/tensor/{image_to_tensor_converter_opencv,image_to_tensor_utils,tensors_to_detections_calculator,tensors_to_landmarks_calculator}.cc`,
  `calculators/tflite/ssd_anchors_calculator.cc`,
  `calculators/util/{non_max_suppression,detection_projection,detections_to_rects,rect_transformation,landmarks_to_detection,landmark_projection,landmarks_smoothing}_calculator*.cc`,
  `util/filtering/{one_euro_filter,low_pass_filter}.cc`.
  The list of 146 landmarks and the blendshape names are copied from `face_blendshapes_graph.cc`.
- The crop rounds like OpenCV's `warpPerspective` (bilinear, positions to 1/32 pixel, values to whole bytes), since
  MediaPipe uses it. Written from its behaviour, no code taken.
- `nn*.c`, `nn_kernels.h` are our own.

The license text is in LICENSE-APACHE-2.0.txt next to this file.
