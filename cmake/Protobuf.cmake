# 자동 다운로드하지 않는다. 생성기와 runtime은 같은 릴리스로 준비한다.
file(READ "${CMAKE_CURRENT_LIST_DIR}/protobuf-dependency.json" protobuf_manifest)
string(JSON protobuf_expected GET "${protobuf_manifest}" cmake_version)
string(JSON protoc_expected GET "${protobuf_manifest}" protoc_version)
find_package(Protobuf CONFIG REQUIRED)
if(NOT Protobuf_VERSION VERSION_EQUAL protobuf_expected)
    message(FATAL_ERROR "Protobuf ${protobuf_expected} required; found ${Protobuf_VERSION}. See README.")
endif()
get_target_property(mo_protoc protobuf::protoc IMPORTED_LOCATION)
get_target_property(protoc_configs protobuf::protoc IMPORTED_CONFIGURATIONS)
foreach(config IN LISTS protoc_configs)
    if(NOT mo_protoc)
        get_target_property(mo_protoc protobuf::protoc IMPORTED_LOCATION_${config})
    endif()
endforeach()
if(NOT mo_protoc)
    message(FATAL_ERROR "Protobuf package must provide an imported protoc executable.")
endif()
execute_process(COMMAND "${mo_protoc}" --version OUTPUT_VARIABLE protoc_actual
    OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE protoc_result)
if(NOT protoc_result EQUAL 0 OR NOT protoc_actual STREQUAL protoc_expected)
    message(FATAL_ERROR "protoc/runtime mismatch: expected ${protoc_expected}, got ${protoc_actual}")
endif()
set(protobuf_generated "${PROJECT_BINARY_DIR}/generated/protocol")
file(MAKE_DIRECTORY "${protobuf_generated}")
add_custom_command(
    OUTPUT "${protobuf_generated}/game.pb.cc" "${protobuf_generated}/game.pb.h"
    COMMAND protobuf::protoc --cpp_out=${protobuf_generated}
        --proto_path=${PROJECT_SOURCE_DIR}/shared/protocol/schema
        "${PROJECT_SOURCE_DIR}/shared/protocol/schema/game.proto"
    DEPENDS "${PROJECT_SOURCE_DIR}/shared/protocol/schema/game.proto" protobuf::protoc
    VERBATIM)
add_library(mo_wire "${protobuf_generated}/game.pb.cc" "${protobuf_generated}/game.pb.h")
target_include_directories(mo_wire PUBLIC "${protobuf_generated}")
target_link_libraries(mo_wire PUBLIC protobuf::libprotobuf)
target_compile_features(mo_wire PUBLIC cxx_std_20)
if(mo_sanitizer_flags)
    target_compile_options(mo_wire PRIVATE ${mo_sanitizer_flags})
    target_link_options(mo_wire PUBLIC ${mo_sanitizer_flags})
endif()
