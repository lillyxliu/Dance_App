# Pose models

MediaPipe's BlazePose models (Google, Apache License 2.0), converted from TFLite to ONNX so
the app can run them with ONNX Runtime. They are committed so building the app needs neither
Python nor a network connection. The build copies this folder next to `Dance_App.exe`.

| File | Source | Input | Outputs |
|---|---|---|---|
| `pose_detection.onnx` | [`pose_detection.tflite`](https://storage.googleapis.com/mediapipe-assets/pose_detection.tflite) | `1x224x224x3` RGB in [-1, 1] | `[1,2254,12]` box + 4 keypoint regressions, `[1,2254,1]` score logits |
| `pose_landmark_full.onnx` | [`pose_landmark_full.tflite`](https://storage.googleapis.com/mediapipe-assets/pose_landmark_full.tflite) | `1x256x256x3` RGB in [0, 1] | `[1,195]` 39 landmarks x (x, y, z, visibility, presence), `[1,1]` pose presence (already a probability), `[1,256,256,1]` segmentation logits, `[1,64,64,39]` heatmap, `[1,117]` world landmarks |

The ONNX files are about twice the size of the TFLite files because the float16 weights are
stored as float32.

## Regenerating

Run `tools/convert_models.ps1`. It downloads the TFLite files, builds a throwaway x64 Python
3.11 venv in `build/model-convert`, and converts with tf2onnx (opset 13) through
`tools/tflite_to_onnx.py`. That wrapper works around two problems: the TFLite interpreter crashes
under x64 emulation on Windows ARM, and the detector's sparse weights aren't supported by tf2onnx.

## SHA-256

```
9ba9dd3d42efaaba86b4ff0122b06f29c4122e756b329d89dca1e297fd8f866c  pose_detection.tflite
e9a5c5cb17f736fafd4c2ec1da3b3d331d6edbe8a0d32395855aeb2cdfd64b9f  pose_landmark_full.tflite
b362abf9e67cfae900e651b40a8ee6ce6765c15e8ddd4aeadc2e26e7969862d5  pose_detection.onnx
779a3734a10baaeef5363d87516045c71a4f69e163fcb90b68949635593d8af6  pose_landmark_full.onnx
```
