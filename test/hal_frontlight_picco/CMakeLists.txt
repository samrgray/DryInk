# Runs DryInk's HAL against the real SDK Picco frontlight driver and the SDK's
# I2C register stub, so the night levels are checked against actual registers.
set(FREEINK_FRONTLIGHT_DIR ${REPO_ROOT}/freeink-sdk/libs/hardware/FrontlightManager)
add_executable(HalFrontlightPiccoTest
  HalFrontlightPiccoTest.cpp
  ${REPO_ROOT}/lib/hal/HalFrontlight.cpp
  ${FREEINK_FRONTLIGHT_DIR}/src/FrontlightManager.cpp)
target_compile_definitions(HalFrontlightPiccoTest PRIVATE FREEINK_DEVICE_PICCO=1)
target_include_directories(HalFrontlightPiccoTest PRIVATE
  stubs
  ${FREEINK_FRONTLIGHT_DIR}/test/host/stubs
  ${FREEINK_FRONTLIGHT_DIR}/include
  ${REPO_ROOT}/freeink-sdk/libs/hardware/BoardConfig/include
  ${REPO_ROOT}/lib/hal)
target_link_libraries(HalFrontlightPiccoTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(HalFrontlightPiccoTest)
