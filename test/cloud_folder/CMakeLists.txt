add_executable(CloudFolderTest
  CloudFolderTest.cpp
  ICloudFolderTest.cpp
  ${REPO_ROOT}/lib/CloudFolder/CloudFolder.cpp
  ${REPO_ROOT}/lib/CloudFolder/ICloudFolder.cpp
  ${REPO_ROOT}/freeink-sdk/libs/network/JsonSax/src/StreamingJsonParser.cpp
  ${REPO_ROOT}/lib/FsHelpers/FsHelpers.cpp
  ${REPO_ROOT}/lib/FsHelpers/NaturalSort.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
)
target_include_directories(CloudFolderTest PRIVATE
  ${REPO_ROOT}/test/fs_helpers/stubs
  ${REPO_ROOT}/test/opds_parser/stubs
  ${REPO_ROOT}/lib/CloudFolder
  ${REPO_ROOT}/freeink-sdk/libs/network/JsonSax/include
  ${REPO_ROOT}/lib/OpdsParser
  ${REPO_ROOT}/lib/expat
  ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/lib/Utf8
)
target_link_libraries(CloudFolderTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(CloudFolderTest)
