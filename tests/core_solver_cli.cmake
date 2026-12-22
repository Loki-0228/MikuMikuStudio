cmake_minimum_required(VERSION 3.21)

foreach(path IN ITEMS TOOL FIXTURE SOLVER FAILURE OUT)
    if(NOT IS_ABSOLUTE "${${path}}")
        message(FATAL_ERROR "${path} must be an absolute path")
    endif()
endforeach()
file(MAKE_DIRECTORY "${OUT}")
execute_process(COMMAND "${FIXTURE}" --write-fixture "${OUT}" COMMAND_ERROR_IS_FATAL ANY)
set(id io.github.mmd-next.bullet3-mms)
set(plugin --solver "${SOLVER}" --solver-id "${id}")

function(sample expected)
    execute_process(COMMAND "${TOOL}" ${DEVICE} solver.pmx --motion sample.vmd ${ARGN}
        WORKING_DIRECTORY "${OUT}" RESULT_VARIABLE status
        OUTPUT_VARIABLE output ERROR_VARIABLE diagnostic TIMEOUT 10)
    if(NOT status STREQUAL expected OR (expected AND NOT diagnostic))
        message(FATAL_ERROR "mms_core ${ARGN} returned ${status}, expected ${expected}\n${output}\n${diagnostic}")
    endif()
    set(report "${output}" PARENT_SCOPE)
    set(reason "${diagnostic}" PARENT_SCOPE)
endfunction()

foreach(i RANGE 0 5)
    file(WRITE "${OUT}/pose-${i}.obj" "stale")
endforeach()
sample(0 --physics 60 ${plugin} --frame 0 --frame .5 --frame .5 --frame 1 --frame 0 --frame 1
    --obj "pose-{index}.obj")
string(REGEX MATCHALL "sample=[0-9]+ frame=[0-9.]+" events "${report}")
if(NOT report MATCHES "solver=${id}" OR NOT events STREQUAL
   "sample=0 frame=0;sample=1 frame=0.5;sample=2 frame=0.5;sample=3 frame=1;sample=4 frame=0;sample=5 frame=1")
    message(FATAL_ERROR "Incorrect plugin sample order\n${report}")
endif()
function(compare a b)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${OUT}/pose-${a}.obj"
        "${OUT}/pose-${b}.obj" COMMAND_ERROR_IS_FATAL ANY)
endfunction()
compare(0 4)
compare(1 2)
compare(3 5)
file(STRINGS "${OUT}/pose-1.obj" vertices REGEX "^v ")
list(GET vertices 2 vertex)
string(REPLACE " " ";" xyz "${vertex}")
list(GET xyz 1 x)
list(GET xyz 2 y)
list(GET xyz 3 z)
# The root starts at X=2. After one 60 Hz step the group weight is 1/6,
# scaling the linear impulse by 1/12. The vertex also follows the bone morph.
if(NOT (x GREATER 2.00832 AND x LESS 2.00835 AND y GREATER -0.02723 AND
        y LESS -0.02721 AND z GREATER 0.08332 AND z LESS 0.08335))
    message(FATAL_ERROR "Unexpected plugin vertex ${vertex}")
endif()

file(WRITE "${OUT}/keep.obj" "previous")
sample(2 ${plugin} --obj keep.obj)
sample(2 --physics 60 --solver "${SOLVER}" --obj keep.obj)
sample(2 --physics 60 --solver-id "${id}" --obj keep.obj)
sample(2 --physics 60 --solver relative.so --solver-id "${id}" --obj keep.obj)
sample(2 --physics 1001 ${plugin} --obj keep.obj)
sample(2 --physics 60 ${plugin} --solver "${SOLVER}" --obj keep.obj)
sample(1 --physics 60 --solver "${OUT}/missing.so" --solver-id "${id}" --obj keep.obj)
sample(1 --physics 60 --solver "${SOLVER}" --solver-id "Invalid" --obj keep.obj)
sample(1 --physics 60 --solver "${FAILURE}" --solver-id test.fail --obj keep.obj)
execute_process(COMMAND "${TOOL}" solver.pmx --physics 60 --solver "" --solver-id "${id}" --obj keep.obj
    WORKING_DIRECTORY "${OUT}" RESULT_VARIABLE status OUTPUT_QUIET ERROR_QUIET)
file(READ "${OUT}/keep.obj" previous)
if(NOT status STREQUAL "2" OR NOT previous STREQUAL "previous")
    message(FATAL_ERROR "Invalid plugin arguments or startup replaced an output")
endif()

# Exercise the alias check on an isolated copy of the module.
file(COPY_FILE "${SOLVER}" "${OUT}/copy.so")
file(SHA256 "${OUT}/copy.so" before)
sample(1 --physics 60 --solver "${OUT}/copy.so" --solver-id "${id}" --obj ./copy.so)
file(SHA256 "${OUT}/copy.so" after)
if(NOT reason MATCHES "refusing to replace" OR NOT after STREQUAL before)
    message(FATAL_ERROR "Output could overwrite the solver")
endif()

file(WRITE "${OUT}/partial-0.obj" "stale")
file(WRITE "${OUT}/partial-1.obj" "previous")
sample(1 --physics 60 --solver "${FAILURE}" --solver-id test.steps --frame 0 --frame .5
    --obj "partial-{index}.obj")
file(READ "${OUT}/partial-1.obj" previous)
if(NOT reason MATCHES "step cancelled" OR NOT previous STREQUAL "previous" OR
   NOT report MATCHES "sample=0 " OR report MATCHES "sample=1 ")
    message(FATAL_ERROR "Rejected step was published or silently used built-in physics\n${report}\n${reason}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${OUT}/partial-0.obj"
    "${OUT}/pose-0.obj" COMMAND_ERROR_IS_FATAL ANY)
file(GLOB staged "${OUT}/.mms-core-*")
if(staged)
    message(FATAL_ERROR "Staging files survived failure ${staged}")
endif()
