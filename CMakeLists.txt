cmake_minimum_required(VERSION 3.7)
project(Filters)

include(filters.cmake)

# Hidden symbols: the mesh_*.c files are in several modules of the same page.
add_definitions(-fpic -fvisibility=hidden)

SET(MESHGLTF_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/dmx_gltf.c
        ${CMAKE_CURRENT_SOURCE_DIR}/mesh_core.c
        ${CMAKE_CURRENT_SOURCE_DIR}/mesh_chunk.c
        ${CMAKE_CURRENT_SOURCE_DIR}/mesh_gltf.c
        ${CMAKE_CURRENT_SOURCE_DIR}/mesh_image.c
)

SET(MESHGLTF_INC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_filter(meshgltf
        "${MESHGLTF_SRC}"
        ""
        []
        ""
        "${MESHGLTF_INC}"
        ""
        "1")
