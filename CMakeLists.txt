cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(espdroid VERSION 1.0.0)

# Build an unsigned ESP-Mosaico IDEA system-update bundle (.irisfw) for
# publishing to the IDEA Center: idf.py build system-update-bundle
set(espdroid_irisfw "${CMAKE_BINARY_DIR}/${PROJECT_NAME}-system-update.irisfw")
add_custom_target(system-update-bundle
    COMMAND ${PYTHON} "${CMAKE_SOURCE_DIR}/tools/make_irisfw.py"
        --project-dir "${CMAKE_SOURCE_DIR}"
        --build-dir "${CMAKE_BINARY_DIR}"
        --release "${PROJECT_VERSION}"
        --output "${espdroid_irisfw}"
    DEPENDS app partition_table_bin "${CMAKE_SOURCE_DIR}/tools/make_irisfw.py"
    BYPRODUCTS "${espdroid_irisfw}"
    COMMENT "Building ESP-Mosaico IDEA system-update bundle"
    VERBATIM)
