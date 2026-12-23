#if defined(CH_ODBC_TEST_WITH_DRIVER_MANAGER)
#    include "driver/platform/platform.h"
#endif

#include "driver/test/gtest_env.h"

#include <gtest/gtest.h>

#if defined(CH_ODBC_TEST_WITH_DRIVER_MANAGER)
#    include <iostream>
#endif

int main(int argc, char * argv[]) {
    ::testing::InitGoogleTest(&argc, argv);

#if defined(CH_ODBC_TEST_WITH_DRIVER_MANAGER)
    // The Windows Driver Manager pools connections for the process when this is set before the first environment is
    // allocated. The bundled unixODBC (2.3.11), which the tests link on Linux and macOS, returns SQL_SUCCESS and does
    // nothing: there, `Pooling = Yes` in odbcinst.ini enables pooling.
    if (TestEnvironment::connectionPooling()) {
        const auto rc = SQLSetEnvAttr(
            SQL_NULL_HENV, SQL_ATTR_CONNECTION_POOLING, reinterpret_cast<SQLPOINTER>(SQL_CP_ONE_PER_DRIVER), SQL_IS_UINTEGER);
        if (!SQL_SUCCEEDED(rc)) {
            std::cerr << "SQLSetEnvAttr(SQL_ATTR_CONNECTION_POOLING) failed: " << rc << std::endl;
            return 1;
        }
    }
#endif

    ::testing::AddGlobalTestEnvironment(new TestEnvironment(argc, argv));
    return RUN_ALL_TESTS();
}
