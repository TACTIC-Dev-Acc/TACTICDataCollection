# Pinned to the "ng" branch of alandtse/CommonLibSSE-NG (formerly alandtse/CommonLibVR), v14.0.0 + docs commits.
# Needed for Skyrim AE 1.7.x: this version has the format-5 Address Library loader and the AE detection that
# treats minor version >= 6 as AE. The 2023 snapshot treated 1.7.x as SE and looked for the wrong file.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO alandtse/CommonLibSSE-NG
    REF 7ded32e4ef2bbef2d38c89617784b9c254d6dec8
    SHA512 af7d4221d38daecdc4034f4474049c4d42673099f65fbc2ed8fcd7deb018443eb72a403aa8dea553e69f4cc0eec1983f176eaa1bd5072c207ccd8ab05538a360
    HEAD_REF ng
)

# SKSE_SUPPORT_PATCH_SAFETY is left off: it only adds write_branch diagnostics and makes CMake download MinHook
# (hde64) at configure time, which a vcpkg build shouldn't do.
vcpkg_configure_cmake(
    SOURCE_PATH "${SOURCE_PATH}"
    PREFER_NINJA
    OPTIONS
        -DSKSE_SUPPORT_XBYAK=ON
        -DSKSE_SUPPORT_PATCH_SAFETY=OFF
        -DBUILD_TESTS=OFF
        -DENABLE_SKYRIM_VR=OFF
)

vcpkg_install_cmake()

vcpkg_cmake_config_fixup(
    PACKAGE_NAME CommonLibSSE
    CONFIG_PATH lib/cmake/CommonLibSSE
)

# Install the helper module that upstream forgets to install.
file(INSTALL
    "${SOURCE_PATH}/cmake/CommonLibSSE.cmake"
    DESTINATION "${CURRENT_PACKAGES_DIR}/share/CommonLibSSE"
)

# Upstream's package config includes the targets file before finding the dependencies, and never finds directxtk,
# so Microsoft::DirectXTK is missing when the targets are defined. Replace it, dependencies first.
file(WRITE "${CURRENT_PACKAGES_DIR}/share/CommonLibSSE/CommonLibSSEConfig.cmake" [=[
include(CMakeFindDependencyMacro)

find_dependency(spdlog CONFIG REQUIRED)
find_dependency(directxtk CONFIG REQUIRED)

include("${CMAKE_CURRENT_LIST_DIR}/CommonLibSSE-targets.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/CommonLibSSE.cmake")
]=])

vcpkg_copy_pdbs()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

# GPL-3.0-or-later with the Modding Exception and the GPL-3.0 Linking Exception
file(INSTALL
    "${SOURCE_PATH}/COPYING.txt"
    "${SOURCE_PATH}/EXCEPTIONS.md"
    DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}"
)
file(INSTALL
    "${SOURCE_PATH}/COPYING.txt"
    DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}"
    RENAME copyright
)
