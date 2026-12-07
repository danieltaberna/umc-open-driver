add_executable(umc22svc WIN32 main.cpp AudioService.cpp WinBridge.cpp umc22svc.rc)
target_link_libraries(umc22svc PRIVATE umc22_usb umc22_dsp shell32 ole32 uuid avrt)
