vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO underorangetree/MandelbrotExplorer
    REF "v${VERSION}"
    SHA512 5efc7189734f280187843998703b12df521e2ea8c8321842c6f35f022c38df5e20929edf9fd6af34f9895906de705a7180e7ea8e2c9caf9fb3769cd9af66f8db
    HEAD_REF main
)

# v0.8.0 evaluates ${CMAKE_INSTALL_INCLUDEDIR} before include(GNUInstallDirs),
# leaving the exported CMake targets without an include directory. The next
# upstream release fixes this; remove the compatibility replacement then.
vcpkg_replace_string("${SOURCE_PATH}/CMakeLists.txt"
    [[$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>]]
    [[$<INSTALL_INTERFACE:include>]]
)

if("video" IN_LIST FEATURES)
    set(MANDELBROT_VIDEO ON)
else()
    set(MANDELBROT_VIDEO OFF)
endif()

if("gpu" IN_LIST FEATURES)
    set(MANDELBROT_GPU ON)
else()
    set(MANDELBROT_GPU OFF)
endif()

if("hp" IN_LIST FEATURES)
    set(MANDELBROT_HP ON)
else()
    set(MANDELBROT_HP OFF)
endif()

if("gui" IN_LIST FEATURES)
    set(MANDELBROT_GUI ON)
else()
    set(MANDELBROT_GUI OFF)
endif()

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DBUILD_TESTING=OFF
        -DMANDELBROT_EXPLORER_WITH_VIDEO=${MANDELBROT_VIDEO}
        -DMANDELBROT_EXPLORER_WITH_GPU=${MANDELBROT_GPU}
        -DMANDELBROT_EXPLORER_WITH_CUDA=OFF
        -DMANDELBROT_EXPLORER_WITH_HP=${MANDELBROT_HP}
        -DMANDELBROT_EXPLORER_WITH_GUI=${MANDELBROT_GUI}
)

vcpkg_cmake_install()

vcpkg_cmake_config_fixup(
    PACKAGE_NAME MandelbrotExplorer
    CONFIG_PATH lib/cmake/MandelbrotExplorer
)

set(MANDELBROT_TOOLS)
if("video" IN_LIST FEATURES)
    list(APPEND MANDELBROT_TOOLS MandelbrotExplorerCLI)
endif()
if("gui" IN_LIST FEATURES)
    list(APPEND MANDELBROT_TOOLS MandelbrotExplorer)
endif()
if(MANDELBROT_TOOLS)
    vcpkg_copy_tools(TOOL_NAMES ${MANDELBROT_TOOLS} AUTO_CLEAN)
    vcpkg_copy_tool_dependencies("${CURRENT_PACKAGES_DIR}/tools/${PORT}")
endif()

vcpkg_copy_pdbs()

file(REMOVE_RECURSE
    "${CURRENT_PACKAGES_DIR}/debug/include"
    "${CURRENT_PACKAGES_DIR}/debug/share"
)

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
