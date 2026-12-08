# Only configured when ONNX Runtime is enabled, because the static runtime is
# very large and the test links it directly.
averunie_add_test(averunie_onnx_session_test OnnxRuntimeSessionTest.cpp
    LIBRARIES averunie_processing onnxruntime::onnxruntime Qt6::Core Qt6::Gui)
