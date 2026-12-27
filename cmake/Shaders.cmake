# Compilation of HLSL shaders with dxc (vcpkg's directx-dxc port) and embedding in
# the executable. A single HLSL source generates:
#   SPIR-V for Vulkan (Linux and Windows)
#   DXIL   for Direct3D 12 (Windows only; on Windows dxc signs the DXIL with dxil.dll)
#
# realms_add_shaders(<target> NAMESPACE <ns> SHADERS <name>:<file.hlsl>:<vs|ps> ...)
# Generates functions <ns>::<name>_spirv() and <ns>::<name>_dxil() that return
# std::span<const std::uint8_t> (empty if the format does not exist on the platform).

find_package(directx-dxc CONFIG REQUIRED)
if(NOT DIRECTX_DXC_TOOL OR NOT EXISTS "${DIRECTX_DXC_TOOL}")
    message(FATAL_ERROR "dxc not found (DIRECTX_DXC_TOOL='${DIRECTX_DXC_TOOL}')")
endif()

# On Linux, vcpkg installs dxc in tools/directx-dxc/ and libdxcompiler.so in lib/, but the
# binary's RPATH is $ORIGIN/../lib (= tools/lib): without help it does not start. It is launched
# with LD_LIBRARY_PATH pointing at the real directory of the imported library.
set(REALMS_DXC_COMMAND "${DIRECTX_DXC_TOOL}")
if(NOT WIN32)
    get_target_property(_dxc_lib Microsoft::DirectXShaderCompiler IMPORTED_LOCATION_RELEASE)
    get_filename_component(_dxc_lib_dir "${_dxc_lib}" DIRECTORY)
    set(REALMS_DXC_COMMAND "${CMAKE_COMMAND}" -E env "LD_LIBRARY_PATH=${_dxc_lib_dir}" "${DIRECTX_DXC_TOOL}")
endif()

function(realms_add_shaders target)
    cmake_parse_arguments(ARG "" "NAMESPACE" "SHADERS" ${ARGN})
    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    file(MAKE_DIRECTORY "${out_dir}")

    set(entries "")
    set(blobs "")
    foreach(spec IN LISTS ARG_SHADERS)
        string(REPLACE ":" ";" parts "${spec}")
        list(GET parts 0 name)
        list(GET parts 1 source)
        list(GET parts 2 stage)
        set(source "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
        set(profile "${stage}_6_0")

        # -WX: a dxc warning breaks the build, the same as in C++.
        set(spirv "${out_dir}/${name}.spv")
        add_custom_command(
            OUTPUT "${spirv}"
            COMMAND ${REALMS_DXC_COMMAND} -nologo -WX -T ${profile} -E main -spirv -fspv-target-env=vulkan1.0
                    -Fo "${spirv}" "${source}"
            DEPENDS "${source}"
            COMMENT "dxc ${name} -> SPIR-V"
            VERBATIM)
        list(APPEND blobs "${spirv}")
        list(APPEND entries "${name}_spirv=${spirv}")

        if(WIN32)
            set(dxil "${out_dir}/${name}.dxil")
            # The [[vk::...]] attributes only apply to SPIR-V; in DXIL they are ignored on purpose.
            add_custom_command(
                OUTPUT "${dxil}"
                COMMAND ${REALMS_DXC_COMMAND} -nologo -WX -Wno-ignored-attributes -T ${profile} -E main
                        -Fo "${dxil}" "${source}"
                DEPENDS "${source}"
                COMMENT "dxc ${name} -> DXIL"
                VERBATIM)
            list(APPEND blobs "${dxil}")
            list(APPEND entries "${name}_dxil=${dxil}")
        else()
            list(APPEND entries "${name}_dxil=")
        endif()
    endforeach()

    string(REPLACE ";" "|" entries_arg "${entries}")
    set(generated "${out_dir}/embedded_shaders.cpp")
    add_custom_command(
        OUTPUT "${generated}"
        COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${generated}" "-DNAMESPACE=${ARG_NAMESPACE}" "-DENTRIES=${entries_arg}"
                -P "${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake"
        DEPENDS ${blobs} "${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake"
        COMMENT "Empaquetando shaders en ${target}"
        VERBATIM)
    target_sources(${target} PRIVATE "${generated}")
endfunction()
