# Native macOS bundle metadata; deployment is performed by macos/deploy.py.
if(APPLE)
    set(IFCN_APP_ICON "${PROJECT_SOURCE_DIR}/src/ui/resources/icons/ifcn.icns")
    target_sources(fcnx_gui PRIVATE "${IFCN_APP_ICON}")
    set_target_properties(fcnx_gui PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_ICON_FILE "ifcn.icns"
        RESOURCE "${IFCN_APP_ICON}"
        OUTPUT_NAME "iFCN"
        MACOSX_BUNDLE_BUNDLE_NAME "iFCN"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.ifcn.desktop"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/src/packaging/macos/Info.plist.in")
endif()
