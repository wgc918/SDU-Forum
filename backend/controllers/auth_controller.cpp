#include "controllers/auth_controller.h"

#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>
#include <json/json.h>
#include <json/value.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "common/api_response.h"
#include "common/errors.h"
#include "common/param_validator.h"
#include "common/request_context.h"
#include "constants.h"
#include "services/auth_service.h"
#include "utils/utils.h"

namespace controller
{
namespace
{

/// 读取 Authorization 头中的 Bearer token；失败抛出未认证异常，由全局异常处理器转换
std::string require_bearer_token(const drogon::HttpRequestPtr& req, common::ErrorContext context)
{
    utils::BearerError bearer_error = utils::BearerError::None;
    auto               token = utils::parse_bearer(req->getHeader("authorization"), &bearer_error);
    if (!token)
        throw common::AppException(common::InternalErrorCode::TokenMissing, std::move(context),
                                   utils::bearer_error_message(bearer_error));
    return *token;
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

}  // namespace

AuthController::AuthController(service::AuthService& auth_service) : m_auth_service(auth_service)
{
}

void AuthController::login(const drogon::HttpRequestPtr&                         req,
                           std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    auto               json = require_json_body(req, {common::ErrorDomain::UserAuth, "login"});
    common::BodyParams param(*json);

    service::dto::LoginRequest request;
    request.user_id  = param.field("user_id")
                           .require_string()
                           .not_empty()
                           .equal_length(kUserIdLength)
                           .trimmed()
                           .value();
    request.password = param.field("password")
                           .require_string()
                           .not_empty()
                           .equal_length(kPasswordLength)
                           .trimmed()
                           .value();

    const service::dto::AuthTokenResponse result = m_auth_service.login(request);

    Json::Value data;
    data["public_id"]         = result.public_id;
    data["token_type"]        = "Bearer";
    data["access_token"]      = result.access_token;
    data["access_token_exp"]  = Json::Int64(result.access_token_exp);
    data["refresh_token"]     = result.refresh_token;
    data["refresh_token_exp"] = Json::Int64(result.refresh_token_exp);

    callback(common::data_response(200, data));
}

void AuthController::signUp(const drogon::HttpRequestPtr&                         req,
                            std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    auto               json = require_json_body(req, {common::ErrorDomain::UserAuth, "signup"});
    common::BodyParams param(*json);

    service::dto::SignUpRequest request;
    request.user_id  = param.field("user_id")
                           .require_string()
                           .not_empty()
                           .equal_length(kUserIdLength)
                           .trimmed()
                           .value();
    request.password = param.field("password")
                           .require_string()
                           .not_empty()
                           .equal_length(kPasswordLength)
                           .trimmed()
                           .value();

    const service::dto::SignUpResponse result = m_auth_service.signUp(request);

    Json::Value data;
    data["public_id"] = result.public_id;
    callback(common::created_response(data));
}

void AuthController::logout(const drogon::HttpRequestPtr&                         req,
                            std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    // 头部放 access_token 载荷放 refresh_token
    const std::string access_token =
        require_bearer_token(req, {common::ErrorDomain::UserAuth, "logout"});

    auto               json = require_json_body(req, {common::ErrorDomain::UserAuth, "logout"});
    common::BodyParams param(*json);

    service::dto::LogoutRequest request;
    request.refresh_token =
        param.field("refresh_token").require_string().not_empty().trimmed().value();
    request.access_token = access_token;

    m_auth_service.logout(request);
    callback(common::no_content_response());
}

void AuthController::refresh_token(const drogon::HttpRequestPtr&                         req,
                                   std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    // 头部放 refresh_token 载荷放 access_token(便于将旧的吊销)
    const std::string refresh_token =
        require_bearer_token(req, {common::ErrorDomain::UserAuth, "refresh_token"});

    auto json = require_json_body(req, {common::ErrorDomain::UserAuth, "refresh_token"});
    common::BodyParams param(*json);

    service::dto::RefreshTokenRequest request;
    request.id            = common::request_ctx.account_id;
    request.refresh_token = refresh_token;
    request.access_token =
        param.field("access_token").require_string().not_empty().trimmed().value();

    const service::dto::AuthTokenResponse result = m_auth_service.refresh_token(request);

    Json::Value data;
    data["public_id"]         = result.public_id;
    data["refresh_token"]     = result.refresh_token;
    data["refresh_token_exp"] = Json::Int64(result.refresh_token_exp);
    data["access_token"]      = result.access_token;
    data["access_token_exp"]  = Json::Int64(result.access_token_exp);
    callback(common::data_response(200, data));
}

void AuthController::logoff(const drogon::HttpRequestPtr&                         req,
                            std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    // 头部放 access_token 载荷放 refresh_token
    const std::string access_token =
        require_bearer_token(req, {common::ErrorDomain::UserAuth, "logoff"});

    auto               json = require_json_body(req, {common::ErrorDomain::UserAuth, "logoff"});
    common::BodyParams param(*json);

    service::dto::LogoffRequest request;
    request.id = common::request_ctx.account_id;
    request.refresh_token =
        param.field("refresh_token").require_string().not_empty().trimmed().value();
    request.access_token = access_token;

    m_auth_service.logoff(request);
    callback(common::no_content_response());
}
}  // namespace controller
