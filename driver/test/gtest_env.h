#pragma once

#include <gtest/gtest.h>

#include <string>
#include <vector>

class TestEnvironment
    : public ::testing::Environment
{
public:
    TestEnvironment(int argc, char * argv[]);
    virtual ~TestEnvironment();
    
    static TestEnvironment & getInstance();

    const std::string& getDSN();

    // True if the environment variable CH_ODBC_TEST_CONNECTION_POOLING is set to a value other than "0": the tests run
    // with the connection pooling of the Driver Manager (see gtest_main.cpp and client_test_base.h).
    static bool connectionPooling();

private:
    static TestEnvironment * environment_;
    
    std::vector<std::string> command_line_params_;
};
