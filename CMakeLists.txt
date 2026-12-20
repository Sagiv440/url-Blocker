cmake_minimum_required(VERSION 3.16)

set(URLBLOCK_VERSION "1.0.0" CACHE STRING "Version, as MAJOR.MINOR.PATCH")
project(url-block VERSION ${URLBLOCK_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Link the MSVC runtime statically, so users don't need the VC++ redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(url-block
    src/main.cpp
    src/proxy.cpp
)

target_include_directories(url-block PRIVATE src)
target_compile_definitions(url-block PRIVATE URLBLOCK_VERSION="${PROJECT_VERSION}")

if(MSVC)
    target_compile_options(url-block PRIVATE /W4 /O2)
else()
    target_compile_options(url-block PRIVATE
        -O2 -Wall -Wextra -Wpedantic
    )
endif()

if(WIN32)
    target_link_libraries(url-block PRIVATE ws2_32 iphlpapi shell32 advapi32)
    target_compile_definitions(url-block PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
    target_link_libraries(url-block PRIVATE pthread)
    # For the portable download. Build on Alpine (musl): glibc does not fully
    # support static linking.
    option(URLBLOCK_STATIC "Link everything statically" OFF)
    if(URLBLOCK_STATIC)
        target_link_options(url-block PRIVATE -static)
    endif()
endif()

# ── Linux install and .deb package ───────────────────────────────────────────
if(UNIX AND NOT APPLE)
    install(TARGETS url-block RUNTIME DESTINATION bin)
    install(FILES url-block.service DESTINATION lib/systemd/system)
    install(FILES blocklist.txt packaging/url-block.conf DESTINATION /etc/url-block)

    set(CPACK_GENERATOR DEB)
    set(CPACK_PACKAGE_NAME url-block)
    set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
    set(CPACK_PACKAGE_CONTACT "url-block maintainers <https://github.com/Sagiv440/url-Blocker>")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "DNS firewall that blocks domains from a blocklist")
    set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
    set(CPACK_STRIP_FILES ON)
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_SECTION net)
    set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/Sagiv440/url-Blocker")
    set(CPACK_DEBIAN_PACKAGE_DEPENDS iptables)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)
    set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
        ${CMAKE_SOURCE_DIR}/packaging/linux/conffiles
        ${CMAKE_SOURCE_DIR}/packaging/linux/postinst
        ${CMAKE_SOURCE_DIR}/packaging/linux/prerm
        ${CMAKE_SOURCE_DIR}/packaging/linux/postrm)
    include(CPack)
endif()
