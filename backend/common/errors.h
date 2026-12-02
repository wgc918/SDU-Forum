#pragma once

#include <json/json.h>

#include <stdexcept>
#include <string>
#include <utility>

namespace common
{

/// 对外的业务错误码：与 HTTP 状态码解耦，便于客户端稳定判断
///
/// 只保留通用的大类，不暴露数据库、缓存、内部模块等实现细节。
/// 客户端应只依赖 error_code_name() 输出的字符串，不要依赖枚举数值。
enum class ErrorCode
{
    // ---- 400 Bad Request ----
    InvalidJson,          // 请求体不是合法 JSON / 无法解析
    InvalidParam,         // 参数缺失、类型错误、取值非法
    UnprocessableEntity,  // 语义校验失败（格式正确但业务上不可处理）

    // ---- 401 Unauthorized ----
    Unauthorized,        // 未认证、凭证缺失或无效
    InvalidCredentials,  // 用户名/密码错误
    TokenExpired,        // 凭证已过期，客户端应刷新或重新登录

    // ---- 403 Forbidden ----
    Forbidden,      // 已认证但无权限
    AccountBanned,  // 账号被限制

    // ---- 404/405/408/409/410 ----
    NotFound,          // 资源不存在
    MethodNotAllowed,  // HTTP 方法不支持
    RequestTimeout,    // 请求或依赖调用超时
    Conflict,          // 资源状态冲突（重复创建、并发修改等）
    Gone,              // 资源已被永久移除

    // ---- 413/415 ----
    PayloadTooLarge,       // 请求体或上传文件过大
    UnsupportedMediaType,  // Content-Type 不支持

    // ---- 429 ----
    TooManyRequests,  // 触发限流

    // ---- 5xx ----
    InternalError,       // 未预期的服务端错误
    NotImplemented,      // 功能尚未实现
    ServiceUnavailable,  // 依赖不可用或服务暂不可用
    Timeout,             // 依赖调用超时（对外可视为 504）
};

/// 对外错误码的固定描述：客户端只展示该文案，不展示内部错误信息
inline std::string to_message(ErrorCode code)
{
    switch (code)
    {
        case ErrorCode::InvalidJson:
            return "invalid request body";
        case ErrorCode::InvalidParam:
            return "invalid request parameter";
        case ErrorCode::UnprocessableEntity:
            return "request cannot be processed";
        case ErrorCode::Unauthorized:
            return "authentication required";
        case ErrorCode::InvalidCredentials:
            return "invalid credentials";
        case ErrorCode::TokenExpired:
            return "credential expired";
        case ErrorCode::Forbidden:
            return "permission denied";
        case ErrorCode::AccountBanned:
            return "account is banned";
        case ErrorCode::NotFound:
            return "resource not found";
        case ErrorCode::MethodNotAllowed:
            return "method not allowed";
        case ErrorCode::RequestTimeout:
            return "request timeout";
        case ErrorCode::Conflict:
            return "resource conflict";
        case ErrorCode::Gone:
            return "resource is no longer available";
        case ErrorCode::PayloadTooLarge:
            return "payload too large";
        case ErrorCode::UnsupportedMediaType:
            return "unsupported media type";
        case ErrorCode::TooManyRequests:
            return "too many requests";
        case ErrorCode::InternalError:
            return "internal server error";
        case ErrorCode::NotImplemented:
            return "not implemented";
        case ErrorCode::ServiceUnavailable:
            return "service temporarily unavailable";
        case ErrorCode::Timeout:
            return "upstream service timeout";
    }
    return "internal server error";
}

/// 错误发生的业务领域，用于日志定位。
enum class ErrorDomain
{
    Common,
    Account,
    UserAuth,
    AdminAuth,
    Ban,
    Comment,
    Post,
    Message,
    Token,
    Infrastructure,
};

inline const char* error_domain_name(ErrorDomain domain) noexcept
{
    switch (domain)
    {
        case ErrorDomain::Common:
            return "common";
        case ErrorDomain::Account:
            return "account";
        case ErrorDomain::UserAuth:
            return "user_auth";
        case ErrorDomain::AdminAuth:
            return "admin_auth";
        case ErrorDomain::Ban:
            return "ban";
        case ErrorDomain::Comment:
            return "comment";
        case ErrorDomain::Post:
            return "post";
        case ErrorDomain::Message:
            return "message";
        case ErrorDomain::Token:
            return "token";
        case ErrorDomain::Infrastructure:
            return "infrastructure";
    }
    return "common";
}

/// 内部错误码，用于服务端日志。
/// 该枚举不应直接作为客户端错误码。
enum class InternalErrorCode
{  // 未分类内部错误
    Unknown,

    // 输入与请求
    InvalidJson,
    InvalidParam,

    // 账号领域
    AccountNotFound,
    AccountAlreadyExists,
    AccountDataInvalid,

    // 认证与权限
    InvalidCredentials,
    Unauthorized,
    Forbidden,
    AccountBanned,
    TokenMissing,
    TokenMalformed,
    TokenSignatureInvalid,
    TokenExpired,
    TokenRevoked,

    // 资源与业务状态
    ResourceNotFound,
    Conflict,
    RateLimited,
    NotImplemented,

    // 基础设施
    DatabaseUnavailable,
    DatabaseOperationFailed,
    CacheUnavailable,
    CacheOperationFailed,
    MessagingUnavailable,
    MessagingOperationFailed,
    Timeout,
    Internal,
};

// 内部错误码描述
inline const char* to_inner_message(InternalErrorCode code) noexcept
{
    switch (code)
    {
        case InternalErrorCode::Unknown:
            return "unknown";
        case InternalErrorCode::InvalidJson:
            return "invalid_json";
        case InternalErrorCode::InvalidParam:
            return "invalid_param";
        case InternalErrorCode::AccountNotFound:
            return "account_not_found";
        case InternalErrorCode::AccountAlreadyExists:
            return "account_already_exists";
        case InternalErrorCode::AccountDataInvalid:
            return "account_data_invalid";
        case InternalErrorCode::InvalidCredentials:
            return "invalid_credentials";
        case InternalErrorCode::Unauthorized:
            return "unauthorized";
        case InternalErrorCode::Forbidden:
            return "forbidden";
        case InternalErrorCode::AccountBanned:
            return "account_banned";
        case InternalErrorCode::TokenMissing:
            return "token_missing";
        case InternalErrorCode::TokenMalformed:
            return "token_malformed";
        case InternalErrorCode::TokenSignatureInvalid:
            return "token_signature_invalid";
        case InternalErrorCode::TokenExpired:
            return "token_expired";
        case InternalErrorCode::TokenRevoked:
            return "token_revoked";
        case InternalErrorCode::ResourceNotFound:
            return "resource_not_found";
        case InternalErrorCode::Conflict:
            return "conflict";
        case InternalErrorCode::RateLimited:
            return "rate_limited";
        case InternalErrorCode::NotImplemented:
            return "not_implemented";
        case InternalErrorCode::DatabaseUnavailable:
            return "database_unavailable";
        case InternalErrorCode::DatabaseOperationFailed:
            return "database_operation_failed";
        case InternalErrorCode::CacheUnavailable:
            return "cache_unavailable";
        case InternalErrorCode::CacheOperationFailed:
            return "cache_operation_failed";
        case InternalErrorCode::MessagingUnavailable:
            return "messaging_unavailable";
        case InternalErrorCode::MessagingOperationFailed:
            return "messaging_operation_failed";
        case InternalErrorCode::Timeout:
            return "timeout";
        case InternalErrorCode::Internal:
            return "internal";
    }
    return "internal";
}

/// 内部错误码 -> 对外错误码
/// 原则：对外只暴露大类，不因内部实现变化影响客户端契约
inline ErrorCode to_error_code(InternalErrorCode internal_code) noexcept
{
    switch (internal_code)
    {
        case InternalErrorCode::InvalidJson:
            return ErrorCode::InvalidJson;

        case InternalErrorCode::InvalidParam:
        case InternalErrorCode::AccountDataInvalid:
            return ErrorCode::InvalidParam;

        case InternalErrorCode::InvalidCredentials:
            return ErrorCode::InvalidCredentials;

        case InternalErrorCode::Unauthorized:
        case InternalErrorCode::TokenMissing:
        case InternalErrorCode::TokenMalformed:
        case InternalErrorCode::TokenSignatureInvalid:
        case InternalErrorCode::TokenRevoked:
            return ErrorCode::Unauthorized;

        case InternalErrorCode::TokenExpired:
            return ErrorCode::TokenExpired;

        case InternalErrorCode::Forbidden:
            return ErrorCode::Forbidden;

        case InternalErrorCode::AccountBanned:
            return ErrorCode::AccountBanned;

        case InternalErrorCode::AccountNotFound:
        case InternalErrorCode::ResourceNotFound:
            return ErrorCode::NotFound;

        case InternalErrorCode::AccountAlreadyExists:
        case InternalErrorCode::Conflict:
            return ErrorCode::Conflict;

        case InternalErrorCode::RateLimited:
            return ErrorCode::TooManyRequests;

        case InternalErrorCode::NotImplemented:
            return ErrorCode::NotImplemented;

        case InternalErrorCode::DatabaseUnavailable:
        case InternalErrorCode::CacheUnavailable:
        case InternalErrorCode::MessagingUnavailable:
            return ErrorCode::ServiceUnavailable;

        case InternalErrorCode::Timeout:
            return ErrorCode::Timeout;

        case InternalErrorCode::Unknown:
        case InternalErrorCode::DatabaseOperationFailed:
        case InternalErrorCode::CacheOperationFailed:
        case InternalErrorCode::MessagingOperationFailed:
        case InternalErrorCode::Internal:
            return ErrorCode::InternalError;

        default:
            return ErrorCode::InternalError;
    }
}

/// 对外错误码的稳定字符串标识（客户端契约）
inline const char* error_code_name(ErrorCode code) noexcept
{
    switch (code)
    {
        case ErrorCode::InvalidJson:
            return "INVALID_JSON";
        case ErrorCode::InvalidParam:
            return "INVALID_PARAM";
        case ErrorCode::UnprocessableEntity:
            return "UNPROCESSABLE_ENTITY";
        case ErrorCode::Unauthorized:
            return "UNAUTHORIZED";
        case ErrorCode::InvalidCredentials:
            return "INVALID_CREDENTIALS";
        case ErrorCode::TokenExpired:
            return "TOKEN_EXPIRED";
        case ErrorCode::Forbidden:
            return "FORBIDDEN";
        case ErrorCode::AccountBanned:
            return "ACCOUNT_BANNED";
        case ErrorCode::NotFound:
            return "NOT_FOUND";
        case ErrorCode::MethodNotAllowed:
            return "METHOD_NOT_ALLOWED";
        case ErrorCode::RequestTimeout:
            return "REQUEST_TIMEOUT";
        case ErrorCode::Conflict:
            return "CONFLICT";
        case ErrorCode::Gone:
            return "GONE";
        case ErrorCode::PayloadTooLarge:
            return "PAYLOAD_TOO_LARGE";
        case ErrorCode::UnsupportedMediaType:
            return "UNSUPPORTED_MEDIA_TYPE";
        case ErrorCode::TooManyRequests:
            return "TOO_MANY_REQUESTS";
        case ErrorCode::InternalError:
            return "INTERNAL_ERROR";
        case ErrorCode::NotImplemented:
            return "NOT_IMPLEMENTED";
        case ErrorCode::ServiceUnavailable:
            return "SERVICE_UNAVAILABLE";
        case ErrorCode::Timeout:
            return "TIMEOUT";
    }
    return "INTERNAL_ERROR";
}

/// 对外错误码 -> HTTP 状态码
inline int http_status(ErrorCode code) noexcept
{
    switch (code)
    {
        case ErrorCode::InvalidJson:
        case ErrorCode::InvalidParam:
            return 400;
        case ErrorCode::Unauthorized:
        case ErrorCode::InvalidCredentials:
        case ErrorCode::TokenExpired:
            return 401;
        case ErrorCode::Forbidden:
        case ErrorCode::AccountBanned:
            return 403;
        case ErrorCode::NotFound:
            return 404;
        case ErrorCode::MethodNotAllowed:
            return 405;
        case ErrorCode::RequestTimeout:
            return 408;
        case ErrorCode::Conflict:
            return 409;
        case ErrorCode::Gone:
            return 410;
        case ErrorCode::PayloadTooLarge:
            return 413;
        case ErrorCode::UnsupportedMediaType:
            return 415;
        case ErrorCode::UnprocessableEntity:
            return 422;
        case ErrorCode::TooManyRequests:
            return 429;
        case ErrorCode::InternalError:
            return 500;
        case ErrorCode::NotImplemented:
            return 501;
        case ErrorCode::ServiceUnavailable:
            return 503;
        case ErrorCode::Timeout:
            return 504;
    }
    return 500;
}

/// 一次错误发生时的业务上下文。
/// operation 建议使用稳定的小写标识，例如 "signup"、"create_post"。
struct ErrorContext
{
    ErrorDomain domain = ErrorDomain::Common;
    std::string operation;
};

/// 业务异常：由 Controller/Service/Repository 层抛出，异常中间件统一转换为 JSON 响应
///
/// - `code()` / `message()`：对外契约，客户端可见
/// - `internal_code()` / `what()`：内部信息，仅写入日志，禁止返回给客户端
class AppException : public std::runtime_error
{
public:
    /// @param code 内部错误码，用于日志定位
    /// @param internal_message 内部错误描述，写入日志；可通过 e.what() 获取
    /// @param details 给前端渲染的结构化补充（不得包含敏感信息）
    explicit AppException(InternalErrorCode code, ErrorContext ctx,
                          const std::string& internal_message,
                          const Json::Value& details = Json::Value())
        : std::runtime_error(internal_message),
          m_internal_code(code),
          m_context(std::move(ctx)),
          m_code(to_error_code(code)),
          m_message(to_message(m_code)),
          m_details(details)
    {
    }

    /// 对外业务错误码
    ErrorCode code() const noexcept
    {
        return m_code;
    }

    /// 内部细分错误码（仅日志）
    InternalErrorCode internal_code() const noexcept
    {
        return m_internal_code;
    }

    /// 对外固定错误描述
    const std::string& message() const noexcept
    {
        return m_message;
    }

    ErrorDomain domain() const noexcept
    {
        return m_context.domain;
    }

    const std::string& operation() const noexcept
    {
        return m_context.operation;
    }

    /// 结构化补充（可为空）
    const Json::Value& details() const noexcept
    {
        return m_details;
    }

private:
    InternalErrorCode m_internal_code;  // 项目内部错误码
    ErrorContext      m_context;        // 错误上下文
    ErrorCode         m_code;           // 对外的业务错误码
    std::string       m_message;        // 对外的固定错误描述
    Json::Value       m_details;        // 结构化补充
};

}  // namespace common
