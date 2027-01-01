# Shared native engines used by the GUI, command-line tools and regression tests.
add_library(autopr STATIC
    layout/algorithms/adaptiveGrid.cpp
    layout/algorithms/clockTrackSeed.cpp
    layout/algorithms/astar.cpp
    layout/algorithms/astarwithphase.cpp
    layout/algorithms/combinationalValidation.cpp
    layout/algorithms/genetic.cpp
    layout/algorithms/graphDrawSearch.cpp
    layout/algorithms/individual.cpp
    layout/algorithms/irregularLayout.cpp
    layout/algorithms/multiAgentLayout.cpp
    layout/algorithms/phaseSolver.cpp
    layout/algorithms/phase_codec.cpp
    layout/grid/grid.cpp
    layout/grid/gridCell.cpp
    layout/grid/patterns.cpp
    layout/sequential/globalPhaseSolver.cpp
    layout/sequential/physicalStateMacro.cpp
    layout/sequential/sequentialIr.cpp
    parsing/circuitGraph.cpp
    parsing/legacyGraphvizRenderer.cpp
    parsing/node.cpp
    parsing/parse.cpp
    mapping/mapping.cpp)
target_include_directories(autopr PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${IFCN_GRAPHVIZ_HEADER_ROOT}")
target_link_libraries(autopr PUBLIC Boost::boost PkgConfig::IFCN_GRAPHVIZ)

add_library(simon INTERFACE)
target_include_directories(simon INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(simon INTERFACE Boost::boost)

if(IFCN_BUILD_LAYOUT_BINDINGS)
    add_subdirectory(layout/backend)
endif()
if(IFCN_BUILD_OGDF_ORDERER)
    add_subdirectory(layout/backend/ogdf)
endif()

find_package(Qt5 REQUIRED COMPONENTS Widgets PrintSupport Svg Network)
find_package(Threads REQUIRED)

# Ship the very same MolFCN sources with developer builds and frozen packages.
set(fabric_root "${CMAKE_CURRENT_SOURCE_DIR}/molecular/pnr/fpga_fabric")
file(GLOB_RECURSE fabric_files CONFIGURE_DEPENDS RELATIVE "${fabric_root}"
    "${fabric_root}/*.py" "${fabric_root}/experiments/*.json.gz")
set(fabric_resources "")
foreach(path IN LISTS fabric_files)
    string(APPEND fabric_resources "<file alias=\"${path}\">${fabric_root}/${path}</file>\n")
endforeach()
configure_file(molecular/fpga_fabric.qrc.in fpga_fabric.qrc @ONLY)
qt5_add_resources(SIM7_RCC molecular/sim7.qrc molecular/array32.qrc
    "${CMAKE_CURRENT_BINARY_DIR}/fpga_fabric.qrc")
add_library(ifcn_molecular STATIC molecular/MolecularDesign.cpp molecular/MolecularSimulation.cpp
    molecular/Array32.cpp molecular/Array32Logic.cpp molecular/Array32Replay.cpp
    molecular/Array32Verilog.cpp molecular/Array32Compiler.cpp ${SIM7_RCC})
target_include_directories(ifcn_molecular PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ifcn_molecular PUBLIC Qt5::Core)
qt5_add_resources(RES_RCC molecular/pnr.qrc "ui/resources/ui_images/images.qrc"
                          ui/resources/interface.qrc
                          layout/SequentialLayout.qrc)

add_library(ifcn_ui OBJECT
    ui/chatfcn/ChatModel.cpp
    ui/chatfcn/ChatPanel.cpp
    ui/chatfcn/MolecularReport.cpp
    ui/chatfcn/Experiment.cpp
    ui/molecular/MolecularPage.cpp
    ui/molecular/Array32Editor.cpp
    ui/molecular/Array32Compile.cpp
    ui/molecular/Array32Plan.cpp
    ui/molecular/Array32Experiments.cpp
    ui/molecular/Array32Inspector.cpp
    ui/molecular/Array32Document.cpp
    ui/molecular/Array32Canvas.cpp
    ui/molecular/Array32Schematic.cpp
    ui/molecular/MolecularCanvas.cpp
    ui/molecular/MolecularEditor.cpp
    ui/molecular/ComparisonJob.cpp
    ui/molecular/Db17Model.cpp
    ui/molecular/ComparisonPlot.cpp
    ui/molecular/MolecularComparison.cpp
    ui/molecular/FabricRouteView.cpp
    ui/molecular/FabricRouteCanvas.cpp
    ui/molecular/FabricSchematic.cpp
    ui/molecular/FabricVoltageDialog.cpp
    ui/molecular/MolecularDocument.cpp
    ui/molecular/MolecularAnalysis.cpp
    ui/UiScale.cpp
    ui/UiLanguage.cpp
    ui/mainwindow/MainWindow.Appearance.cpp
    ui/mainwindow/MainWindow.Workspace.cpp
    ui/widgets/PreferencesDialog.cpp
    ui/widgets/PreviewSelector.cpp
    ui/widgets/DesktopTray.cpp
    ui/widgets/VerilogSourceEditor.cpp
    ui/mainwindow/MainWindow.h
    ui/mainwindow/DesignHome.cpp
    ui/mainwindow/DesignFile.cpp
    ui/mainwindow/DesignPreview.cpp
    ui/mainwindow/TabbedMainWindow.cpp
    ui/mainwindow/WindowMenuBar.cpp
    ui/mainwindow/MainWindow.Core.cpp
    ui/mainwindow/MainWindow.MenuToolbar.cpp
    ui/mainwindow/MainWindow.Edit.cpp
    ui/mainwindow/MainWindow.Tiles.cpp
    ui/mainwindow/MainWindow.ViewScene.cpp
    ui/mainwindow/MainWindow.Circuit.cpp
    ui/mainwindow/MainWindow.Status.cpp
    ui/mainwindow/MainWindow.Logic.cpp
    ui/mainwindow/MainWindow.IoContraction.cpp
    ui/items/QCADCellItem.cpp
    ui/items/QCATile.cpp
    ui/view/QCADView.cpp
    ui/view/QCADTileOverview.cpp
    ui/view/QCADView.Start.cpp
    ui/view/QCADScene.cpp
    ui/view/QCADScene.ClockMenu.cpp
    ui/items/QCADClockScheme.cpp
    simulation/SimulationManager.cpp
    power/EnergyRun.cpp
    layout/LayoutPaths.cpp
    layout/VerilogHandler.cpp
    layout/SequentialLayout.cpp
    mapping/GateLevelMapping.cpp
    mapping/CellLevelIoContraction.cpp
    mapping/MappingExecutor.cpp
    ui/widgets/LayerComboBox.cpp
    ui/widgets/CircuitSchematicView.cpp
    ui/widgets/CircuitSchematicView.Source.cpp
    ui/widgets/LayeredStructure3DView.h
    ui/widgets/LayeredStructure3DView.cpp
    ui/widgets/CustomStatusBar.cpp
    ui/widgets/plotWidget.cpp
    ui/widgets/WaveformData.cpp
    ui/widgets/waveformwindow.cpp
    ui/widgets/typewindow.cpp
    ui/widgets/VectorModel.cpp
    ui/widgets/AlgorithmReferencesDialog.cpp
    ui/widgets/ContactUsDialog.cpp
    ui/widgets/UpdateDialog.cpp
    ui/widgets/LayoutDialog.cpp
    ui/widgets/EnergySettingsDialog.cpp
    ui/widgets/SimulationSettingsDialog.cpp
    ui/widgets/EnergyResultsDialog.cpp
    ${RES_RCC})

set_target_properties(ifcn_ui PROPERTIES AUTOMOC ON)
target_link_libraries(ifcn_ui PUBLIC ifcn_molecular autopr simon Threads::Threads ${Boost_LIBRARIES}
    Qt5::Widgets Qt5::PrintSupport Qt5::Svg Qt5::Network)
target_compile_definitions(ifcn_ui PRIVATE
    IFCN_PROJECT_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    IFCN_PROJECT_BINARY_DIR="${PROJECT_BINARY_DIR}")

add_executable(fcnx_gui ui/main_gui.cpp)
target_link_libraries(fcnx_gui PRIVATE ifcn_ui)
target_compile_definitions(fcnx_gui PRIVATE IFCN_VERSION="${PROJECT_VERSION}")
if(TARGET iFCN_Lab)
    add_dependencies(fcnx_gui iFCN_Lab)
endif()

# The GUI invokes these helpers as separate processes.
foreach(tool IN ITEMS ifcn_sequential_pnr ifcn_paper_cyclic_pnr)
    add_executable(${tool} layout/${tool}.cpp)
    target_link_libraries(${tool} PRIVATE autopr)
    add_dependencies(fcnx_gui ${tool})
endforeach()

if(IFCN_BUILD_LAYOUT_BINDINGS OR IFCN_BUILD_TOOLS OR IFCN_BUILD_TESTS OR IFCN_LARGE_CUDA)
    add_executable(ifcn_large_2ddwave layout/large2ddwave/RankOptimizer.cpp)
    # Millions of rank moves are also performed by interactive debug builds.
    if(MSVC)
        target_compile_options(ifcn_large_2ddwave PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2>)
    else()
        target_compile_options(ifcn_large_2ddwave PRIVATE -O3)
    endif()
    if(IFCN_LARGE_CUDA)
        # Keep CUDA optional at runtime. A CPU-only installation and the
        # original solver remain independent of the CUDA driver and toolkit.
        add_executable(ifcn_large_2ddwave_cuda
            layout/large2ddwave/RankOptimizer.cpp
            layout/large2ddwave/CudaPacking.cu)
        target_compile_definitions(ifcn_large_2ddwave_cuda PRIVATE IFCN_LARGE_CUDA=1)
        set_target_properties(ifcn_large_2ddwave_cuda PROPERTIES
            CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED ON CUDA_RUNTIME_LIBRARY Static)
        target_compile_options(ifcn_large_2ddwave_cuda PRIVATE
            "$<$<COMPILE_LANGUAGE:CUDA>:-O3>")
        if(MSVC)
            target_compile_options(ifcn_large_2ddwave_cuda PRIVATE
                "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CONFIG:Debug>>>:/O2>")
        else()
            target_compile_options(ifcn_large_2ddwave_cuda PRIVATE
                "$<$<COMPILE_LANGUAGE:CXX>:-O3>")
        endif()
        add_dependencies(fcnx_gui ifcn_large_2ddwave_cuda)
    endif()
    # The CLI counts millions of physical sites even in an interactive debug
    # session. Keep its mapper optimized independently of the GUI debug build.
    add_executable(ifcn_mapping_metrics mapping/ifcn_mapping_metrics.cpp mapping/mapping.cpp
                   layout/algorithms/phase_codec.cpp)
    target_include_directories(ifcn_mapping_metrics PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT MSVC)
        target_compile_options(ifcn_mapping_metrics PRIVATE -O3)
    endif()
    add_dependencies(fcnx_gui ifcn_mapping_metrics ifcn_large_2ddwave)
endif()

if(IFCN_BUILD_TOOLS OR IFCN_BUILD_TESTS)
    add_executable(ifcn_combinational_pnr layout/ifcn_combinational_pnr.cpp)
    target_link_libraries(ifcn_combinational_pnr PRIVATE autopr)
    # Newer versions of the embedded Boost.JSON call Boost.Charconv.
    if(TARGET Boost::charconv)
        target_link_libraries(ifcn_combinational_pnr PRIVATE Boost::charconv)
    endif()
    if(WIN32)
        target_compile_definitions(ifcn_combinational_pnr PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()

    add_executable(ifcn_physical_state_layout layout/ifcn_physical_state_layout.cpp)
    target_link_libraries(ifcn_physical_state_layout PRIVATE autopr)

    add_executable(ifcn_physical_benchmark simulation/ifcn_physical_benchmark.cpp)
    target_link_libraries(ifcn_physical_benchmark PRIVATE simon)

    add_executable(ifcn_energy_analysis power/ifcn_energy_analysis.cpp)
    target_link_libraries(ifcn_energy_analysis PRIVATE autopr simon)
endif()

# Physical experiments use the same optional helpers as the research CLI.
if(TARGET ifcn_combinational_pnr)
    add_dependencies(fcnx_gui ifcn_combinational_pnr ifcn_energy_analysis ifcn_physical_benchmark)
endif()
