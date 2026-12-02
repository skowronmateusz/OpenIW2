# Fuzz targets (tests/fuzz/README.md). Always built: a replay program per target, run by the test fuzz_<name> over the
# target's own seeds and its committed regression inputs (tests/fuzz/regress/<name>). With -DIW2_FUZZ=ON (a Clang with
# libFuzzer) the same sources link against libFuzzer instead, and the tests labelled `fuzz` run each target for a short
# while (IW2_FUZZ_SMOKE_SECONDS); tools/fuzz.sh runs them for longer.
set(IW2_FUZZ_SMOKE_SECONDS 60 CACHE STRING "Seconds per fuzz target in the ctest smoke run (label fuzz)")

function(iw2_fuzz_target name)
  set(exe fuzz_${name})
  add_executable(${exe} tests/fuzz/fuzz_${name}.cpp tests/fuzz/fuzz_main.cpp)
  target_include_directories(${exe} PRIVATE tests/fuzz)
  target_link_libraries(${exe} PRIVATE ${ARGN})
  set(_regress ${CMAKE_SOURCE_DIR}/tests/fuzz/regress/${name})
  if(IW2_FUZZ)
    target_compile_definitions(${exe} PRIVATE IW2_LIBFUZZER=1)
    target_link_options(${exe} PRIVATE -fsanitize=fuzzer)
    add_test(NAME fuzzsmoke_${name}
             COMMAND ${CMAKE_SOURCE_DIR}/tests/fuzz/smoke.sh $<TARGET_FILE:${exe}> ${CMAKE_BINARY_DIR}/fuzz-smoke/${name}
                     ${_regress} ${IW2_FUZZ_SMOKE_SECONDS})
    set_tests_properties(fuzzsmoke_${name} PROPERTIES LABELS fuzz TIMEOUT 600
                         ENVIRONMENT "IW2_LOG=0;IW2_LOG_DIR=${CMAKE_BINARY_DIR}/test-logs")
  else()
    add_test(NAME fuzz_${name} COMMAND ${exe} ${_regress})
    set_tests_properties(fuzz_${name} PROPERTIES ENVIRONMENT "IW2_LOG=0;IW2_LOG_DIR=${CMAKE_BINARY_DIR}/test-logs")
  endif()
endfunction()

# Network input (docs/spec/net.md).
iw2_fuzz_target(msg iw2_net)
iw2_fuzz_target(delta iw2_net)
iw2_fuzz_target(netchan iw2_net)
iw2_fuzz_target(oob iw2_net)
iw2_fuzz_target(client iw2_net)
iw2_fuzz_target(server iw2_net)

# Files (docs/spec/filesystem.md, d3dbsp.md, xmodel.md, xanim.md, material.md, sound.md, ui.md, gsc.md, savegame.md).
iw2_fuzz_target(zip iw2_fs)
iw2_fuzz_target(d3dbsp iw2_game)
iw2_fuzz_target(xmodel iw2_assets)
iw2_fuzz_target(xanim iw2_assets)
iw2_fuzz_target(material iw2_assets)
iw2_fuzz_target(iwi iw2_assets)
iw2_fuzz_target(soundalias iw2_audio)
iw2_fuzz_target(str iw2_assets iw2_fs)
iw2_fuzz_target(menu iw2_ui)
iw2_fuzz_target(console iw2_net iw2_ui)
iw2_fuzz_target(gsc iw2_script)
iw2_fuzz_target(savegame iw2_game)
