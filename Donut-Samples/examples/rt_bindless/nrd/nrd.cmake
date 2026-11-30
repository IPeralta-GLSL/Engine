if(NOT TARGET NRD)
    if(UNIX)
        set(NRD_LIBRARY "${CMAKE_CURRENT_LIST_DIR}/lib/linux/libNRD.a")
    else()
        set(NRD_LIBRARY "${CMAKE_CURRENT_LIST_DIR}/lib/windows/NRD.lib")
    endif()

    add_library(NRD STATIC IMPORTED GLOBAL)
    set_target_properties(NRD PROPERTIES
        IMPORTED_LOCATION "${NRD_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}/include")
endif()

set(NRD_SHADER_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/shaders")
