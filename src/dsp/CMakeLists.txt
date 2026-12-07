add_library(umc22_dsp STATIC Params.cpp Mixer.cpp)
target_include_directories(umc22_dsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
