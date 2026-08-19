# Fallback module for Linux distro packages of lodepng, which do not ship a
# CMake config package. vcpkg (used on Windows) provides its own lodepngConfig.cmake,
# so this module is only consulted when CONFIG mode fails to find one.
find_path(lodepng_INCLUDE_DIR NAMES lodepng.h)
find_library(lodepng_LIBRARY NAMES lodepng)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(lodepng
    REQUIRED_VARS lodepng_LIBRARY lodepng_INCLUDE_DIR
)

if(lodepng_FOUND AND NOT TARGET lodepng)
    add_library(lodepng UNKNOWN IMPORTED)
    set_target_properties(lodepng PROPERTIES
        IMPORTED_LOCATION "${lodepng_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${lodepng_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(lodepng_INCLUDE_DIR lodepng_LIBRARY)
