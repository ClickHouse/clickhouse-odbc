#pragma once

#include "driver/platform/platform.h"

#include <Poco/Environment.h>

#include <chrono>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <sstream>

#include <cstdlib>
#include <cstring>

inline std::optional<std::string> get_env_var(const std::string & name) {
    if (Poco::Environment::has(name)) {
        return Poco::Environment::get("TZ");
    }

    return {};
}

inline void unsetEnvVar(const std::string & name) {
#ifdef _win_
    Poco::Environment::set(name, "");
#else
    if (unsetenv(name.c_str()) != 0) {
        throw std::runtime_error("Failed to unset environment variable " + name + ": " + std::strerror(errno));
    }
#endif
}

inline void setEnvVar(const std::string & name, const std::optional<std::string> & value) {
    if (value.has_value()) {
        Poco::Environment::set(name, value.value());
    }
    else {
        unsetEnvVar(name);
    }
}

inline bool compareOptionalSqlTimeStamps(std::optional<SQL_TIMESTAMP_STRUCT> a, std::optional<SQL_TIMESTAMP_STRUCT> b)
{
    if (!a && !b)
        return true;
    else if (!a || !b)
        return false;

    return
        a->year == b->year &&
        a->month == b->month &&
        a->day == b->day &&
        a->hour == b->hour &&
        a->minute == b->minute &&
        a->second == b->second &&
        a->fraction == b->fraction;
}

inline bool compareOptionalSqlTimeStamps(std::optional<SQL_TIME_STRUCT> a, std::optional<SQL_TIME_STRUCT> b)
{
    if (!a && !b)
        return true;
    else if (!a || !b)
        return false;

    return
        a->hour == b->hour &&
        a->minute == b->minute &&
        a->second == b->second;
}

