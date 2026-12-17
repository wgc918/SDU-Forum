#include "controllers/admin/user_ban_controller.h"

#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>
#include <json/json.h>
#include <json/value.h>

#include <chrono>
#include <cstdint>
#include <ctime>
#include <functional>
#include <iomanip>
#include <memory>
#include <optional>
#include <sstream>
#include <string>

#include "common/api_response.h"
#include "common/ban_enums.h"
#include "common/errors.h"
#include "common/param_validator.h"
#include "common/request_context.h"
#include "controllers/constants.h"
#include "repositories/blacklist_repository.h"
#include "services/admin/user_ban_service.h"

namespace admin::controller
{
namespace
{

[[noreturn]] void throw_invalid_param(const char* operation, const std::string& message)
{
    throw common::AppException(common::InternalErrorCode::InvalidParam,
                               {common::ErrorDomain::Ban, operation}, message);
}

/// 读取并校验 JSON 请求体
std::shared_ptr<Json::Value> require_json_body(const drogon::HttpRequestPtr& req,
                                               common::ErrorContext          context)
{
    auto json = req->getJsonObject();
    if (json == nullptr)
        throw common::AppException(common::InternalErrorCode::InvalidJson, std::move(context),
                                   "request body must be a valid JSON object");
    return json;
}

// ---------------- 查询参数解析 ----------------

/// 解析可选的时间过滤条件，格式 YYYY-MM-DD HH:MM:SS
std::optional<repository::Timestamp> parse_time(const std::string value, const std::string& name,
                                                const char* operation)
{
    std::tm            tm_buf{};
    std::istringstream input(value);
    input >> std::get_time(&tm_buf, "%Y-%m-%d %H:%M:%S");
    if (input.fail() || input.peek() != std::char_traits<char>::eof())
        throw_invalid_param(operation, name + " must be formatted as YYYY-MM-DD HH:MM:SS");

    const std::time_t seconds = std::mktime(&tm_buf);
    if (seconds == static_cast<std::time_t>(-1))
        throw_invalid_param(operation, name + " is not a valid datetime");
    return repository::Timestamp(std::chrono::seconds(seconds));
}

// ---------------- 响应序列化 ----------------

int64_t to_unix_seconds(repository::Timestamp value)
{
    return std::chrono::duration_cast<std::chrono::seconds>(value.time_since_epoch()).count();
}

Json::Value list_entry_to_json(const admin::service::dto::ListBanEntry& entry)
{
    Json::Value item;
    item["user_id"]   = entry.user_id;
    item["nike_name"] = entry.nike_name;
    item["ban_at"]    = Json::Int64(to_unix_seconds(entry.ban_at));
    item["exp_at"]    = entry.exp_at == repository::kPermanentExpire
                            ? Json::Value(Json::nullValue)
                            : Json::Value(Json::Int64(to_unix_seconds(entry.exp_at)));
    item["reason"]    = entry.reason;
    item["status"]    = entry.status;
    return item;
}

Json::Value ban_page_to_json(const admin::service::dto::BanPageResponse& page)
{
    Json::Value data;
    data["page"]      = Json::UInt64(page.page);
    data["page_size"] = Json::UInt64(page.page_size);
    data["total"]     = Json::UInt64(page.total);

    Json::Value items(Json::arrayValue);
    for (const auto& entry : page.item)
        items.append(list_entry_to_json(entry));
    data["items"] = items;
    return data;
}

}  // namespace

UserBanController::UserBanController(admin::service::UserBanService& user_ban_service)
    : m_service(user_ban_service)
{
}

void UserBanController::ban(const drogon::HttpRequestPtr&                         req,
                            std::function<void(const drogon::HttpResponsePtr&)>&& callback,
                            const uint64_t                                        account_id)
{
    if (account_id == 0)
        throw_invalid_param("ban", "account_id must be greater than 0");

    auto               json = require_json_body(req, {common::ErrorDomain::Ban, "ban"});
    common::BodyParams param(*json);

    admin::service::dto::BanRequest request;
    request.id          = account_id;
    request.operator_id = common::current_admin_id();

    const int reason_code = param.field("reason_code").require_int().asInt().value();
    if (reason_code < 0 || reason_code > 0xFFFF ||
        !ban::IsReasonCodeValid(static_cast<uint16_t>(reason_code)))
        throw_invalid_param("ban", "reason_code is invalid");
    request.reason_code = static_cast<ban::ReasonCode>(reason_code);

    const int ban_type = param.field("ban_type").require_int().asInt().value();
    if (ban_type < 0 || ban_type > 0xFF || !ban::IsBanTypeValid(static_cast<uint8_t>(ban_type)))
        throw_invalid_param("ban", "ban_type is invalid");
    request.type = static_cast<ban::BanType>(ban_type);

    const int time_type = param.field("time_type").require_int().asInt().value();
    if (time_type != 0 && time_type != 1 && time_type != 2 && time_type != kPermanentTimeType)
        throw_invalid_param("ban", "time_type must be 0, 1, 2 or 65535");
    request.time_type = static_cast<uint16_t>(time_type);

    const uint64_t time = param.field("time").optional().require_uint64().asUint64().value_or(0);
    if (time_type != kPermanentTimeType)
    {
        if (time == 0)
            throw_invalid_param("ban", "time must be greater than 0");
        if (time > 0xFFFFFFFF)
            throw_invalid_param("ban", "time is out of range");
    }
    request.time = static_cast<uint32_t>(time);

    request.reason = param.field("reason")
                         .optional()
                         .require_string()
                         .not_empty()
                         .max_length(kReasonMaxLength)
                         .trimmed()
                         .value_or("");
    request.ref_id = param.field("ref_id").optional().require_uint64().asUint64().value_or(0);
    request.source = ban::string_to_ban_source(
        param.field("source").require_string().not_empty().trimmed().value());

    m_service.ban(request);
    callback(common::no_content_response());
}

void UserBanController::unban(const drogon::HttpRequestPtr&                         req,
                              std::function<void(const drogon::HttpResponsePtr&)>&& callback,
                              const uint64_t                                        account_id)
{
    if (account_id == 0)
        throw_invalid_param("unban", "account_id must be greater than 0");

    auto               json = require_json_body(req, {common::ErrorDomain::Ban, "unban"});
    common::BodyParams param(*json);

    admin::service::dto::UnbanRequest request;
    request.id          = account_id;
    request.operator_id = common::current_admin_id();

    const int ban_type = param.field("ban_type").require_int().asInt().value();
    if (ban_type < 0 || ban_type > 0xFF || !ban::IsBanTypeValid(static_cast<uint8_t>(ban_type)))
        throw_invalid_param("unban", "ban_type is invalid");
    request.type = static_cast<ban::BanType>(ban_type);

    request.reason = param.field("reason")
                         .require_string()
                         .not_empty()
                         .max_length(kReasonMaxLength)
                         .trimmed()
                         .value();

    m_service.unban(request);
    callback(common::no_content_response());
}

void UserBanController::get_history(const drogon::HttpRequestPtr&                         req,
                                    std::function<void(const drogon::HttpResponsePtr&)>&& callback,
                                    const uint64_t account_id)
{
    if (account_id == 0)
        throw_invalid_param("history", "account_id must be greater than 0");

    common::QueryParams param(req);

    admin::service::dto::BanHistoryRequest request;
    request.id   = account_id;
    request.page = param.field("page").require().asInt().value();
    request.page_size =
        param.field("page_size").optional().require().asInt().value_or(kDefaultPageSize);

    const int ban_type = param.field("ban_type").require().asInt().value();
    if (ban_type < 0 || ban_type > 0xFF || !ban::IsBanTypeValid(static_cast<uint8_t>(ban_type)))
        throw_invalid_param("ban", "ban_type is invalid");
    request.type = static_cast<ban::BanType>(ban_type);

    const admin::service::dto::BanPageResponse result = m_service.get_ban_history(request);
    callback(common::data_response(200, ban_page_to_json(result)));
}

void UserBanController::get_blacklist(
    const drogon::HttpRequestPtr&                         req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    common::QueryParams param(req);

    admin::service::dto::BanQueryRequest request;
    request.page = param.field("page").require().asInt().value();
    request.page_size =
        param.field("page_size").optional().require().asInt().value_or(kDefaultPageSize);

    const int reason_code = param.field("reason_code").asInt().value();
    if (reason_code < 0 || reason_code > 0xFFFF ||
        !ban::IsReasonCodeValid(static_cast<uint16_t>(reason_code)))
        throw_invalid_param("get blacklist", "reason_code is invalid");
    request.reason = static_cast<ban::ReasonCode>(reason_code);

    const int ban_type = param.field("ban_type").require().asInt().value();
    if (ban_type < 0 || ban_type > 0xFF || !ban::IsBanTypeValid(static_cast<uint8_t>(ban_type)))
        throw_invalid_param("get blacklist", "ban_type is invalid");
    request.type = static_cast<ban::BanType>(ban_type);

    request.status = ban::string_to_ban_status(
        param.field("status").optional().require().trimmed().value_or(""));
    request.from = parse_time(param.field("from").optional().require().trimmed().value_or(""),
                              "from", "get blacklist");
    request.to   = parse_time(param.field("to").optional().require().trimmed().value_or(""), "to",
                              "get blacklist");
    request.id   = param.field("account_id").optional().require().asInt().value_or(0);

    const admin::service::dto::BanPageResponse result = m_service.search_blacklist(request);
    callback(common::data_response(200, ban_page_to_json(result)));
}

}  // namespace admin::controller
