include(../compileshaders.cmake)

file(GLOB globalshaders "BRDF.inc.hlsl" "global_inc.hlsl" "vulkan.hlsli" "renderParmSet0.inc.hlsl" "renderParmSet1.inc.hlsl" "renderParmSet2.inc.hlsl" "renderParmSet3.inc.hlsl" "renderParmSet4.inc.hlsl" "renderParmSet5.inc.hlsl" "renderParmSet6.inc.hlsl" "renderParmSet7.inc.hlsl" "renderParmSet8.inc.hlsl" "renderParmSet9.inc.hlsl" "renderParmSet10.inc.hlsl" "renderParmSet11.inc.hlsl" "renderParmSet12.inc.hlsl" "renderParmSet13.inc.hlsl" "renderParmSet14.inc.hlsl")
file(GLOB builtins "builtin/*.hlsl")
file(GLOB debug "builtin/debug/*hlsl")
file(GLOB fog "builtin/fog/*hlsl")
file(GLOB legacy "builtin/legacy/*hlsl")
file(GLOB lighting "builtin/lighting/*hlsl")
file(GLOB post "builtin/post/*hlsl")
file(GLOB ssao "builtin/SSAO/*hlsl")
file(GLOB ssgi "builtin/SSGI/*hlsl")
file(GLOB video "builtin/video/*hlsl")
file(GLOB vr "builtin/VR/*hlsl")
file(GLOB usershaders "*.hlsl")

list(REMOVE_ITEM usershaders ${globalshaders})

set(shaders ${globalshaders} ${builtins} ${debug} ${fog} ${legacy} ${lighting} ${post} ${ssao} ${ssgi} ${video} ${vr} ${usershaders})

source_group("builtin" FILES ${builtins})
source_group("builtin/debug" FILES ${debug})
source_group("builtin/fog" FILES ${fog})
source_group("builtin/legacy" FILES ${legacy})
source_group("builtin/lighting" FILES ${lighting})
source_group("builtin/post" FILES ${post})
source_group("builtin/SSAO" FILES ${ssao})
source_group("builtin/SSGI" FILES ${ssgi})
source_group("builtin/video" FILES ${video})
source_group("builtin/VR" FILES ${vr})
source_group("global" FILES ${globalshaders})

source_group("user" FILES ${usershaders})


# The local Ammo Skin profile keeps generated engine and PT shaders under build/.
option(PT_BASELINE "Build the Windows Ammo Skin renderer profile" OFF)
if(PT_BASELINE)
    if(NOT WIN32 OR NOT USE_VULKAN OR STANDALONE)
        message(FATAL_ERROR "PT_BASELINE requires a non-standalone Windows Vulkan build")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(PT_SLANGC NAMES slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
    get_filename_component(PT_SDK_BIN "${PT_SLANGC}" DIRECTORY)
    set(PT_CLEAN "${CMAKE_CURRENT_SOURCE_DIR}/../renderer/clean")
    set(PT_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/pt-baseline/BuildPtShaders.py")
    set(PT_RUNTIME "${CMAKE_BINARY_DIR}/pt-profile/runtime")
    file(GLOB_RECURSE PT_STAGE_INPUTS CONFIGURE_DEPENDS
        "${PT_CLEAN}/shaders/*.slang" "${PT_CLEAN}/shaders/*.hlsl"
        "${PT_CLEAN}/shaders/*.hlsli" "${PT_CLEAN}/shaders/*.inc")
    add_custom_command(OUTPUT "${PT_RUNTIME}/shaders/compiled.stamp"
        COMMAND "${Python3_EXECUTABLE}" "${PT_SCRIPT}" "${PT_CLEAN}"
            "${PT_RUNTIME}/shaders" "${PT_SDK_BIN}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${PT_RUNTIME}/shaders/compiled.stamp"
        DEPENDS "${PT_SCRIPT}" "${PT_CLEAN}/shaders/Package.json" ${PT_STAGE_INPUTS}
        VERBATIM)
    # Ship the stock authoring data with the same runtime that provides the shaders.
    set(PT_EFFECT_DATA)
    foreach(name IN ITEMS stock-lights.v1 card-view.v1)
        set(source "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/pt-baseline/${name}")
        set(target "${PT_RUNTIME}/base/pt/effects/${name}")
        add_custom_command(OUTPUT "${target}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${PT_RUNTIME}/base/pt/effects"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${source}" "${target}"
            DEPENDS "${source}"
            VERBATIM)
        list(APPEND PT_EFFECT_DATA "${target}")
    endforeach()
    add_custom_target(PtBaselineShaders DEPENDS "${PT_RUNTIME}/shaders/compiled.stamp" ${PT_EFFECT_DATA})
endif()


if(STANDALONE)
    compile_shaders_all_platforms(
        TARGET Shaders
        CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/shaders.cfg
        OUTPUT_BASE ${CMAKE_CURRENT_SOURCE_DIR}/../../content/renderprogs2
        SHADER_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
        SOURCES ${shaders}
    )
else()
    set(engine_shader_output "${CMAKE_CURRENT_SOURCE_DIR}/../../base/renderprogs2")
    if(PT_BASELINE)
        set(engine_shader_output "${PT_RUNTIME}/base/renderprogs2")
    endif()
    compile_shaders_all_platforms(
        TARGET Shaders
        CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/shaders.cfg
        OUTPUT_BASE "${engine_shader_output}"
        SHADER_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
        SOURCES ${shaders}
    )
endif()

if(PT_BASELINE)
    add_dependencies(Shaders PtBaselineShaders)
endif()
