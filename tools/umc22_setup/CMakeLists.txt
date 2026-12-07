add_executable(umc22_setup main.cpp)
target_link_libraries(umc22_setup PRIVATE setupapi cfgmgr32 newdev)
# Changing a device's driver always needs elevation, so ask for it up front.
target_link_options(umc22_setup PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
