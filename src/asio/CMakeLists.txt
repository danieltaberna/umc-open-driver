set(ASIOSDK_DIR ${PROJECT_SOURCE_DIR}/third_party/asiosdk CACHE PATH "Steinberg ASIO SDK")
if(NOT EXISTS ${ASIOSDK_DIR}/common/iasiodrv.h)
  message(WARNING "ASIO SDK not found in ${ASIOSDK_DIR}: skipping umc22_asio.dll")
  return()
endif()

add_library(umc22_asio SHARED Umc22Asio.cpp umc22_asio.def)
# 32-bit hosts need a 32-bit DLL; it sits next to the 64-bit one and talks to the same service.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  set_target_properties(umc22_asio PROPERTIES OUTPUT_NAME umc22_asio32)
endif()
target_include_directories(umc22_asio PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. ${ASIOSDK_DIR}/common)
target_link_libraries(umc22_asio PRIVATE avrt shell32 ole32 uuid advapi32)

# Test host: loads the driver like a DAW would (CoCreateInstance on the registered CLSID).
add_executable(asio_host_test asio_host_test.cpp)
target_include_directories(asio_host_test PRIVATE ${ASIOSDK_DIR}/common)
target_link_libraries(asio_host_test PRIVATE ole32 uuid)
