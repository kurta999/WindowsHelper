# Fallback module for Linux distro packages of hidapi, which do not ship a
# CMake config package. vcpkg (used on Windows) provides its own hidapi-config.cmake,
# so this module is only consulted when CONFIG mode fails to find one.
find_package(PkgConfig QUIET)

if(PkgConfig_FOUND)
    pkg_check_modules(HIDAPI_HIDRAW QUIET hidapi-hidraw)
    if(NOT HIDAPI_HIDRAW_FOUND)
        pkg_check_modules(HIDAPI_LIBUSB QUIET hidapi-libusb)
    endif()
endif()

if(HIDAPI_HIDRAW_FOUND)
    set(hidapi_FOUND TRUE)
    set(hidapi_INCLUDE_DIRS "${HIDAPI_HIDRAW_INCLUDE_DIRS}")
    set(hidapi_LIBRARIES "${HIDAPI_HIDRAW_LINK_LIBRARIES}")
    set(hidapi_CFLAGS_OTHER "${HIDAPI_HIDRAW_CFLAGS_OTHER}")
elseif(HIDAPI_LIBUSB_FOUND)
    set(hidapi_FOUND TRUE)
    set(hidapi_INCLUDE_DIRS "${HIDAPI_LIBUSB_INCLUDE_DIRS}")
    set(hidapi_LIBRARIES "${HIDAPI_LIBUSB_LINK_LIBRARIES}")
    set(hidapi_CFLAGS_OTHER "${HIDAPI_LIBUSB_CFLAGS_OTHER}")
else()
    set(hidapi_FOUND FALSE)
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(hidapi REQUIRED_VARS hidapi_FOUND)

if(hidapi_FOUND AND NOT TARGET hidapi::hidapi)
    add_library(hidapi::hidapi INTERFACE IMPORTED)
    set_target_properties(hidapi::hidapi PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${hidapi_INCLUDE_DIRS}"
        INTERFACE_LINK_LIBRARIES "${hidapi_LIBRARIES}"
        INTERFACE_COMPILE_OPTIONS "${hidapi_CFLAGS_OTHER}"
    )
endif()
