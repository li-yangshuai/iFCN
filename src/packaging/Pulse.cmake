# PULSE uses the double-precision FFTW ABI. Include only the solver, examples
# and verified records, never a local cache, virtual environment or user run.
find_library(IFCN_FFTW3 NAMES fftw3 libfftw3-3 libfftw3.so.3)
option(IFCN_REQUIRE_PULSE_LIBRARY "Require the prebuilt PULSE library for desktop packages" OFF)
set(pulse_dir src/molecular/pulse)
if(IFCN_FFTW3)
    add_library(ifcn_pulse SHARED "${PROJECT_SOURCE_DIR}/${pulse_dir}/screen.cpp")
    target_link_libraries(ifcn_pulse PRIVATE "${IFCN_FFTW3}")
    set_target_properties(ifcn_pulse PROPERTIES
        PREFIX "" WINDOWS_EXPORT_ALL_SYMBOLS ON
        LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/${pulse_dir}"
        RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/${pulse_dir}")
    add_dependencies(fcnx_gui ifcn_pulse)
    install(TARGETS ifcn_pulse LIBRARY DESTINATION "${pulse_dir}" RUNTIME DESTINATION "${pulse_dir}")
elseif(IFCN_REQUIRE_PULSE_LIBRARY)
    message(FATAL_ERROR "Install FFTW3 (double precision) to package PULSE.")
else()
    message(WARNING "PULSE CPU simulations require FFTW3. The prebuilt solver will be unavailable.")
endif()

if(WIN32)
    set(IFCN_PULSE_CUDA_DIR "" CACHE PATH "Prebuilt Windows CUDA plugins and cuFFT runtime")
    if(IFCN_PULSE_CUDA_DIR)
        foreach(name IN ITEMS prepare.dll gpu.dll cufft64_11.dll)
            install(FILES "${IFCN_PULSE_CUDA_DIR}/${name}" DESTINATION "${pulse_dir}/gpu")
        endforeach()
        install(FILES "${IFCN_PULSE_CUDA_DIR}/NVIDIA-CUDA.txt" DESTINATION LICENSES)
    endif()
endif()

# Keep development builds and the shipped desktop application on the same paths.
file(GLOB_RECURSE molecular_runtime CONFIGURE_DEPENDS RELATIVE "${PROJECT_SOURCE_DIR}"
    "src/molecular/nand/*" "src/molecular/pulse/*")
foreach(file IN LISTS molecular_runtime)
    if(file MATCHES "/(_check|__pycache__|build)/" OR NOT file MATCHES "(Makefile|\\.(md|py|cpp|hpp|cu|cuh|mk|json|qll|txt|m))$")
        continue()
    endif()
    get_filename_component(dest "${file}" DIRECTORY)
    configure_file("${file}" "${PROJECT_BINARY_DIR}/${file}" COPYONLY)
    install(FILES "${file}" DESTINATION "${dest}")
endforeach()
install(DIRECTORY "${PROJECT_SOURCE_DIR}/results/PULSE" DESTINATION results)
install(FILES "${PROJECT_SOURCE_DIR}/src/molecular/sim7/LICENSE" DESTINATION src/molecular/sim7)
