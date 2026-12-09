idf_component_register(
    SRCS "clu_satel.c"
    INCLUDE_DIRS "include"
    REQUIRES clu_lua lua
    PRIV_REQUIRES clu_proto mbedtls lwip esp_timer esp_hw_support
)
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    clu_lua_embed(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/satel.lua")
endif()
