cmake_minimum_required(VERSION 3.24)
project(Engine3D LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Enable sanitizers (address and undefined) for the engine target only

include(FetchContent)

# 1. SDL3 Oficial
FetchContent_Declare(
    SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.2.6
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(SDL3)

# 2. vk-bootstrap OFICIAL (charles-lunarg, não a URL inventada!)
FetchContent_Declare(
    vk-bootstrap
    GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap.git
    GIT_TAG main
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(vk-bootstrap)

# 3. Vulkan do Sistema
find_package(Vulkan REQUIRED)

# 4. Compilação de Shaders via glslc
find_program(GLSLC glslc REQUIRED)
set(SHADER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(SHADER_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY ${SHADER_BINARY_DIR})

file(GLOB SHADER_SOURCES "${SHADER_SOURCE_DIR}/*.vert" "${SHADER_SOURCE_DIR}/*.frag")
set(COMPILED_SHADERS "")
foreach(SHADER ${SHADER_SOURCES})
    get_filename_component(FILENAME ${SHADER} NAME)
    set(OUTPUT "${SHADER_BINARY_DIR}/${FILENAME}.spv")
    add_custom_command(
        OUTPUT ${OUTPUT}
        COMMAND ${GLSLC} ${SHADER} -o ${OUTPUT}
        DEPENDS ${SHADER}
        COMMENT "Compilando shader ${FILENAME} -> SPIR-V"
        VERBATIM
    )
    list(APPEND COMPILED_SHADERS ${OUTPUT})
endforeach()
add_custom_target(Shaders ALL DEPENDS ${COMPILED_SHADERS})

# 5. Executável
file(GLOB_RECURSE ENGINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
add_executable(engine ${ENGINE_SOURCES})
add_dependencies(engine Shaders)

# Linkando tudo corretamente
target_link_libraries(engine PRIVATE 
    SDL3::SDL3 
    vk-bootstrap::vk-bootstrap 
    Vulkan::Vulkan
)

# Apply sanitizers and strict warnings only to the engine target
target_compile_options(engine PRIVATE
    -fsanitize=address,undefined
    -g
    -Wall
    -Wextra
    -Wpedantic
)
target_link_options(engine PRIVATE -fsanitize=address,undefined)
target_include_directories(engine PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")