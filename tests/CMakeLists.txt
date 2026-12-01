# Repository-level tests (component tests live next to their component).
hp2_add_test(selftest SOURCES selftest.cpp)
hp2_add_test(test_uipack SOURCES test_uipack.cpp ${PROJECT_SOURCE_DIR}/native/src/uipack.cpp LIBS bcrypt)  # UI Pack manifest validation (ADR 0027)
target_include_directories(test_uipack PRIVATE ${PROJECT_SOURCE_DIR}/native/src)
