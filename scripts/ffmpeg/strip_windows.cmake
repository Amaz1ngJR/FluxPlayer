cmake_minimum_required(VERSION 3.16)

# 从同一份原始 DLL 生成候选文件，避免增量安装时对上次裁剪的副本再次操作。
set(dll "avformat-61.dll")
get_filename_component(source_dir "${FFMPEG_BIN}" REALPATH)
get_filename_component(stage_dir "${STAGE}" REALPATH)
if(NOT EXISTS "${source_dir}/${dll}" OR NOT EXISTS "${stage_dir}/${dll}"
        OR source_dir STREQUAL stage_dir)
    message(FATAL_ERROR "Expected separate FFmpeg and staging directories containing ${dll}")
endif()

# 比较两个 PE 节的完整十六进制转储（包括地址、序号和名称）。
# 使用相同的相对文件名，避免 objdump 的标题带入不同目录。
function(read_tables directory output)
    execute_process(COMMAND "${OBJDUMP}" -s -j .edata -j .idata "${dll}"
        WORKING_DIRECTORY "${directory}" RESULT_VARIABLE status OUTPUT_VARIABLE tables)
    if(NOT status STREQUAL "0" OR NOT tables MATCHES "[.]edata" OR NOT tables MATCHES "[.]idata")
        message(FATAL_ERROR "Cannot inspect PE exports/imports in ${directory}/${dll}")
    endif()
    set(${output} "${tables}" PARENT_SCOPE)
endfunction()

read_tables("${source_dir}" original)
set(work "${stage_dir}/.strip")
file(MAKE_DIRECTORY "${work}")
execute_process(COMMAND "${STRIP}" --strip-unneeded --preserve-dates
    -o "${work}/${dll}" "${source_dir}/${dll}"
    RESULT_VARIABLE status)
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "MinGW strip failed for ${dll}: ${status}")
endif()
read_tables("${work}" candidate)
if(NOT original STREQUAL candidate)
    message(FATAL_ERROR "Stripping changed the PE exports/imports of ${dll}")
endif()
file(SIZE "${source_dir}/${dll}" before)
file(SIZE "${work}/${dll}" after)
file(RENAME "${work}/${dll}" "${stage_dir}/${dll}")
message(STATUS "${dll}: ${before} -> ${after} bytes, PE exports/imports unchanged")
