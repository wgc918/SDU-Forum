#pragma once
#include <json/value.h>

#include "repositories/repository.h"
#include "services/admin/ban_service.h"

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

inline Json::Value ban_dto_to_json(admin::service::dto::BanDto& ban_dto)
{
    using namespace std::chrono;
    Json::Value data;
    data["ban_at"] = Json::Int64(duration_cast<seconds>(ban_dto.ban_at.time_since_epoch()).count());
    if (ban_dto.exp_at == repository::kPermanentExpire)
        data["exp_at"] = Json::Value(Json::nullValue);
    else
        data["exp_at"] =
            Json::Int64(duration_cast<seconds>(ban_dto.exp_at.time_since_epoch()).count());
    data["type"]     = ban_dto.ban_type;
    data["reason"]   = ban_dto.ban_reason;
    data["duration"] = ban_dto.duration;
    return data;
}
}  // namespace service
