#pragma once
#include "repositories/repository.h"

namespace service
{

inline int64_t unix_now()
{
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

inline repository::Timestamp to_timestamp(int64_t unix_seconds)
{
    return repository::Timestamp(std::chrono::seconds(unix_seconds));
}
}  // namespace service
