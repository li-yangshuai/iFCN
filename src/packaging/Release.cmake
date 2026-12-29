include("${PROJECT_SOURCE_DIR}/src/packaging/Pulse.cmake")
# Install application/runtime files and the curated examples/documentation.
# Build trees, regression executables, and generated fixtures stay out of packages.
# CMake determines the target kind when install() is declared.
if(APPLE)
    include("${PROJECT_SOURCE_DIR}/src/packaging/MacPackage.cmake")
    install(TARGETS fcnx_gui BUNDLE DESTINATION .)
else()
    install(TARGETS fcnx_gui RUNTIME DESTINATION bin)
endif()

set(IFCN_MOLECULAR_ROUTER_DIR "" CACHE PATH "Directory containing the packaged SIM(7) router and notices")
if(IFCN_MOLECULAR_ROUTER_DIR)
    install(PROGRAMS "${IFCN_MOLECULAR_ROUTER_DIR}/ifcn_molecular_pnr${CMAKE_EXECUTABLE_SUFFIX}"
            DESTINATION bin)
    install(FILES "${IFCN_MOLECULAR_ROUTER_DIR}/ifcn_molecular_pnr-LICENSES.txt" DESTINATION .)
endif()

foreach(IFCN_RUNTIME_TOOL IN ITEMS
        ifcn_mapping_metrics
        ifcn_large_2ddwave
        ifcn_large_2ddwave_cuda
        ifcn_combinational_pnr
        ifcn_sequential_pnr
        ifcn_paper_cyclic_pnr
        ifcn_physical_state_layout
        ifcn_energy_analysis
        ifcn_physical_benchmark
        ifcn_ogdf_layer_order)
    if(TARGET ${IFCN_RUNTIME_TOOL})
        install(TARGETS ${IFCN_RUNTIME_TOOL} RUNTIME DESTINATION bin)
    endif()
endforeach()

if(UNIX AND NOT APPLE)
    configure_file("${PROJECT_SOURCE_DIR}/src/packaging/ifcn.in"
                   "${PROJECT_BINARY_DIR}/ifcn" @ONLY)
    install(PROGRAMS "${PROJECT_BINARY_DIR}/ifcn" DESTINATION .)
endif()

if(IFCN_BUILD_LAYOUT_BINDINGS)
    install(TARGETS iFCN_Lab
        LIBRARY DESTINATION python/lib
        RUNTIME DESTINATION python/lib)
    # main/test_normal_graph_draw.py is the production GUI backend entry point.
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/src/layout/backend/src/algorithm"
        DESTINATION src/layout/backend/src
        FILES_MATCHING PATTERN "*.py"
        PATTERN "__pycache__" EXCLUDE
        PATTERN "tests" EXCLUDE)
    install(FILES "${PROJECT_SOURCE_DIR}/src/layout/backend/requirements.txt"
        DESTINATION src/layout/backend)
endif()

# Optional local ChatFCN analyses use only the Python standard library.
foreach(module IN ITEMS __init__ frontend logic layout_validation verify_logic chatfcn chatfcn_waveform)
    install(FILES "${PROJECT_SOURCE_DIR}/src/layout/python/ifcn/${module}.py"
            DESTINATION src/layout/python/ifcn)
endforeach()

install(DIRECTORY "${PROJECT_SOURCE_DIR}/doc/"
    DESTINATION doc FILES_MATCHING PATTERN "*.png" PATTERN "*.md" PATTERN "*.molfcn")
# The desktop package only needs the editable layouts from the results archive.
install(DIRECTORY "${PROJECT_SOURCE_DIR}/results/"
    DESTINATION results FILES_MATCHING PATTERN "*.ifcn")
install(DIRECTORY "${PROJECT_SOURCE_DIR}/benchmarks/"
    DESTINATION benchmarks FILES_MATCHING
    PATTERN "*.v" PATTERN "*.sv"
    PATTERN "__pycache__" EXCLUDE)
install(FILES
    "${PROJECT_SOURCE_DIR}/LICENSE"
    "${PROJECT_SOURCE_DIR}/NOTICE"
    "${PROJECT_SOURCE_DIR}/README.md"
    "${PROJECT_SOURCE_DIR}/README.en.md"
    DESTINATION .)
install(FILES "${PROJECT_SOURCE_DIR}/src/packaging/GPL-3.0.txt" DESTINATION src/packaging)
install(FILES "${PROJECT_SOURCE_DIR}/benchmarks/README.md" DESTINATION benchmarks)

set(CPACK_GENERATOR "TGZ")
set(CPACK_PACKAGE_NAME "iFCN")
set(CPACK_PACKAGE_VENDOR "iFCN contributors")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "iFCN circuit design, layout, and simulation")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/li-yangshuai/iFCN")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/src/packaging/GPL-3.0.txt")
set(CPACK_PACKAGE_FILE_NAME
    "iFCN-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)

if(WIN32)
    include("${PROJECT_SOURCE_DIR}/src/packaging/WindowsPackage.cmake")
endif()
include(CPack)
