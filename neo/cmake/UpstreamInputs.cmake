# Keep the upstream renderer tables, fallback probes and icon outside Git.
# Only verified files are copied to the build tree. Never include an external
# engine directory ahead of the project's own headers.
set(RBDOOM_SOURCE_ROOT "$ENV{RBDOOM_SOURCE_ROOT}" CACHE PATH "Unmodified RBDOOM-3-BFG source root")
if(NOT IS_DIRECTORY "${RBDOOM_SOURCE_ROOT}/neo/renderer")
    message(FATAL_ERROR "Set RBDOOM_SOURCE_ROOT to the RBDOOM-3-BFG source tree. See docs/PATH-TRACER-USAGE-AND-CVARS.md.")
endif()
set(PT_INPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/upstream-inputs")
function(pt_upstream_input path output expected)
    set(input "${RBDOOM_SOURCE_ROOT}/${path}")
    if(path MATCHES "[.]h$")
        file(READ "${input}" contents)
        string(REPLACE "\r\n" "\n" contents "${contents}")
        string(SHA256 actual "${contents}")
    else()
        file(SHA256 "${input}" actual)
    endif()
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Unexpected ${path}. Use the source revision in docs/PATH-TRACER-USAGE-AND-CVARS.md.")
    endif()
    configure_file("${input}" "${PT_INPUT_DIR}/${output}" COPYONLY)
endfunction()

pt_upstream_input(neo/renderer/Image_env_UAC_lobby_spec.h Image_env_UAC_lobby_spec.h
    b3c45231e5c5ea855c7d47f772f19657258c071634b6aa6a21adffeb7dcd58c2)
pt_upstream_input(neo/renderer/Image_env_UAC_lobby_amb.h Image_env_UAC_lobby_amb.h
    dbb638f516ed547a9399742d064d1e140c65c3e901a0031a39a0e67eaba55cce)
pt_upstream_input(neo/renderer/Image_blueNoiseVC_2.h Image_blueNoiseVC_2.h
    bae9435fa7330ab7e9050d1cf43859d94e01678570bc45c28b1a22cae061770f)
pt_upstream_input(neo/renderer/Image_brdfLut.h Image_brdfLut.h
    9fa513db547b4855fae1d88ef906abe5b969ca98cffd2a2e4942e92798e51b54)
pt_upstream_input(neo/sys/win32/rc/res/doom.ico res/doom.ico
    9f64b15643fb63e1297846e167ac54cf07e35bd1ce1083e81e72858a3ae2e5fc)
