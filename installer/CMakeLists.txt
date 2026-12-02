cmake_minimum_required(VERSION 3.30)
add_library(fomod_plus_installer SHARED)
set_property(TARGET fomod_plus_installer PROPERTY CXX_STANDARD 20)

target_include_directories(
        fomod_plus_installer
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../share
        ${MO2_UIBASE_INCLUDE_DIRS}
        ${MO2_ARCHIVE_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

set(project_type plugin)
project(fomod_plus_installer)

target_link_libraries(fomod_plus_installer PRIVATE mo2::uibase fomod_plus_share pugixml nlohmann_json::nlohmann_json dbghelp)
mo2_configure_plugin(fomod_plus_installer WARNINGS OFF PRIVATE_DEPENDS)

# Ensure PDB is generated
target_compile_options(fomod_plus_installer PRIVATE $<$<CONFIG:RelWithDebInfo>:/Zi>)
target_link_options(fomod_plus_installer PRIVATE $<$<CONFIG:RelWithDebInfo>:/DEBUG>)

# Install PDB alongside DLL
install(FILES $<TARGET_PDB_FILE:fomod_plus_installer>
        DESTINATION ${CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO}
        CONFIGURATIONS RelWithDebInfo
        OPTIONAL)

mo2_install_target(fomod_plus_installer)
