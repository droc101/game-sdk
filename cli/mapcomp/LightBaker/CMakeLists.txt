set(CMAKE_CXX_STANDARD 23)

FetchContent_Declare(
        Luna
        GIT_REPOSITORY https://github.com/NBT22/Luna
        GIT_TAG a90acda57af91ae6e3492c437ca10c45ed99e6bd
        GIT_PROGRESS TRUE
)
FetchContent_MakeAvailable(Luna)

add_library(LightBaker INTERFACE)

target_sources(LightBaker INTERFACE
        include/AccelerationStructure.hpp
        src/AccelerationStructure.cpp
        include/LightBaker.hpp
        src/LightBaker.cpp
        include/Lightmap.hpp
        src/Lightmap.cpp
        include/Lightmaps.hpp
        include/NsightManager.h
        src/NsightManager.cpp
        include/RenderdocManager.h
        src/RenderdocManager.cpp
        include/Scene.hpp
        src/Scene.cpp
        include/ShaderLight.hpp
        src/ShaderLight.cpp
        include/VulkanContext.hpp
        src/VulkanContext.cpp
)

target_include_directories(LightBaker INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/../" "${CMAKE_CURRENT_SOURCE_DIR}/include")

target_link_libraries(LightBaker INTERFACE Luna)
