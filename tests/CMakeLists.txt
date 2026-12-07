add_executable(umc22_tests test_main.cpp test_descriptors.cpp test_scheduler.cpp test_dsp.cpp test_resampler.cpp)
target_link_libraries(umc22_tests PRIVATE umc22_usb umc22_dsp)
target_compile_definitions(umc22_tests PRIVATE UMC22_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
add_test(NAME umc22_tests COMMAND umc22_tests)
