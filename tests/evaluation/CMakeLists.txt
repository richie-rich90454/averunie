# OCR accuracy evaluation.
#
# Synthetic renders measure character error rate, word error rate and
# bounding-box IoU against a known reference. See README.md.
averunie_add_test(averunie_ocr_accuracy_test OcrAccuracyTest.cpp MAIN own
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)

# The executable is run from the project root so a relative TESSDATA_PREFIX
# (for example .deps/tessdata) resolves the same way as from the command line.
# TESSDATA_PREFIX itself is forwarded from the environment at test time; when
# it is unset, the project-local model directory is used as a convenience.
set(_ocr_eval_environment "")
if(DEFINED ENV{TESSDATA_PREFIX} AND NOT "$ENV{TESSDATA_PREFIX}" STREQUAL "")
    list(APPEND _ocr_eval_environment "TESSDATA_PREFIX=$ENV{TESSDATA_PREFIX}")
elseif(EXISTS "${CMAKE_SOURCE_DIR}/.deps/tessdata")
    list(APPEND _ocr_eval_environment "TESSDATA_PREFIX=${CMAKE_SOURCE_DIR}/.deps/tessdata")
endif()

set_tests_properties(averunie_ocr_accuracy_test PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    ENVIRONMENT "${_ocr_eval_environment}")
