add_library(umc22_usb STATIC
  UacDescriptors.cpp
  HubDescriptorReader.cpp
  WinUsbDevice.cpp
  IsoEngine.cpp
)
target_include_directories(umc22_usb PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(umc22_usb PUBLIC setupapi cfgmgr32 winusb avrt)
