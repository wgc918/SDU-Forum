#include "services/auth_service.h"

#include <json/value.h>

#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <utility>

#include "auth/token_signer.h"
#include "common/ban_enums.h"
#include "common/errors.h"
#include "common/request_context.h"
#include "config/app_config.h"
#include "log.h"
#include "repositories/account_repository.h"
#include "repositories/token_repository.h"
#include "security/password_hasher.h"
#include "services.h"
#include "services/admin/ban_service.h"
#include "utils/utils.h"

namespace service
{
namespace
{

std::string token_hash(const repository::TokenRepository& token_repo, const std::string& token)
{
    return utils::hmac_sha256_base64url(token_repo.hash_secret(), token);
}

// 生成对外公开 ID：prefix + '_' + base62
std::string make_public_id(const std::string& prefix = "usr", std::size_t rand_len = 20)
{
    if (rand_len < 12 || rand_len > 32)
        throw std::invalid_argument("rand_len must be 12..32");
    return prefix + "_" + utils::rand_str(rand_len);
}

/// 双 Token 绑定关系：access 与 refresh 的 sub、sid 必须一致
bool same_session(const infra::TokenPayload& access, const infra::TokenPayload& refresh)
{
    return access.sub == refresh.sub && access.sid == refresh.sid;
}

[[noreturn]] void throw_auth_error(common::InternalErrorCode code, const char* operation,
                                   const std::string& message,
                                   const Json::Value& details = Json::Value())
{
    throw common::AppException(code, {common::ErrorDomain::UserAuth, operation}, message, details);
}

}  // namespace

AuthService::AuthService(repository::AccountRepository& account, repository::TokenRepository& token,
                         admin::service::BanService& ban_service,
                         const infra::JwtConfig&     jwt_config)
    : m_account_repo(account),
      m_token_repo(token),
      m_ban_service(ban_service),
      m_access_signer(jwt_config.access_secret, jwt_config.issuer),
      m_refresh_signer(jwt_config.refresh_secret, jwt_config.issuer),
      m_access_ttl_seconds(jwt_config.access_token_ttl_seconds()),
      m_refresh_ttl_seconds(jwt_config.refresh_token_ttl_seconds())
{
}

dto::AuthTokenResponse AuthService::login(const dto::LoginRequest& request)
{
    auto account = m_account_repo.find_by_user_id(request.user_id);

    // 账号不存在与密码错误返回同一结果，避免泄露账号是否存在
    bool credentials_valid =
        account.has_value() &&
        infra::verify_password(
            request.password,
            infra::PasswordHash{account->credential.hash, account->credential.salt,
                                static_cast<int>(account->credential.iterations)});
    if (!credentials_valid)
    {
        LOGW("request_id=%s login failed: user_id=%s", common::current_request_id().c_str(),
             request.user_id.c_str());
        throw_auth_error(common::InternalErrorCode::InvalidCredentials, "login",
                         "user id or password is incorrect");
    }
    auto ban_dto = m_ban_service.is_banned(account->id, ban::BanType::All);
    if (ban_dto.has_value())
    {
        LOGW("request_id=%s login failed: user_id=%s is banned all",
             common::current_request_id().c_str(), request.user_id.c_str());
        Json::Value data;
        using namespace std::chrono;
        data["ban_at"]   = duration_cast<seconds>(ban_dto->ban_at.time_since_epoch()).count();
        data["exp_at"]   = duration_cast<seconds>(ban_dto->exp_at.time_since_epoch()).count();
        data["type"]     = ban_dto->ban_type;
        data["reason"]   = ban_dto->ban_reason;
        data["duration"] = ban_dto->duration;
        throw_auth_error(common::InternalErrorCode::AccountBanned, "login", "account is banned all",
                         data);
    }

    ban_dto = m_ban_service.is_banned(account->id, ban::BanType::Login);
    if (ban_dto.has_value())
    {
        LOGW("request_id=%s login failed: user_id=%s is banned",
             common::current_request_id().c_str(), request.user_id.c_str());
        Json::Value data;
        using namespace std::chrono;
        data["ban_at"]   = duration_cast<seconds>(ban_dto->ban_at.time_since_epoch()).count();
        data["exp_at"]   = duration_cast<seconds>(ban_dto->exp_at.time_since_epoch()).count();
        data["type"]     = ban_dto->ban_type;
        data["reason"]   = ban_dto->ban_reason;
        data["duration"] = ban_dto->duration;
        throw_auth_error(common::InternalErrorCode::AccountBanned, "login", "account is banned",
                         data);
    }

    // 登录时生成会话 ID，access 与 refresh 共用；刷新时沿用
    const std::string sid = infra::make_session_id();
    auto access  = m_access_signer.sign(account->public_id, infra::kUserRole, infra::kUserAudience,
                                        sid, infra::kAccessTokenType, m_access_ttl_seconds);
    auto refresh = m_refresh_signer.sign(account->public_id, infra::kUserRole, infra::kUserAudience,
                                         sid, infra::kRefreshTokenType, m_refresh_ttl_seconds);

    LOGI("request_id=%s login succeeded: user_id=%s", common::current_request_id().c_str(),
         request.user_id.c_str());

    dto::AuthTokenResponse result;
    result.public_id         = account->public_id;
    result.access_token      = std::move(access.value);
    result.access_token_exp  = access.expires_at;
    result.refresh_token     = std::move(refresh.value);
    result.refresh_token_exp = refresh.expires_at;
    return result;
}

dto::SignUpResponse AuthService::signUp(const dto::SignUpRequest& request)
{
    // 服务层保证用户账号不重复
    if (m_account_repo.exists_by_user_id(request.user_id))
    {
        LOGW("request_id=%s sign up failed: user_id=%s is existed",
             common::current_request_id().c_str(), request.user_id.c_str());
        throw_auth_error(common::InternalErrorCode::AccountAlreadyExists, "signup",
                         "user_id is existed");
    }

    const infra::PasswordHash password_hash = infra::hash_password(request.password);

    repository::CreateAccountParams params;
    params.public_id  = make_public_id();
    params.user_id    = request.user_id;
    params.credential = {password_hash.hash, password_hash.salt,
                         static_cast<uint32_t>(password_hash.iterations)};

    auto created = m_account_repo.create(params);
    if (!created)
    {
        // create 在 public_id 唯一冲突时返回 std::nullopt
        LOGW("request_id=%s sign up failed: user_id=%s is existed",
             common::current_request_id().c_str(), request.user_id.c_str());
        throw_auth_error(common::InternalErrorCode::Conflict, "signup", "public_id is existed");
    }

    LOGI("request_id=%s sign up succeed: user_id=%s", common::current_request_id().c_str(),
         request.user_id.c_str());
    return dto::SignUpResponse{created->public_id};
}

void AuthService::logout(const dto::LogoutRequest& request)
{
    auto refresh = m_refresh_signer.parse(request.refresh_token);
    auto access  = m_access_signer.parse(request.access_token);

    if (refresh.token_type != infra::kRefreshTokenType || refresh.aud != infra::kUserAudience ||
        !same_session(access, refresh))
    {
        LOGW("request_id=%s logout failed: access and refresh token binding mismatch",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "logout",
                         "token binding mismatch");
    }

    repository::InsertTokenParams refresh_param{token_hash(m_token_repo, request.refresh_token),
                                                infra::kRefreshTokenType,
                                                to_timestamp(refresh.expires_at)};
    repository::InsertTokenParams access_param{token_hash(m_token_repo, request.access_token),
                                               infra::kAccessTokenType,
                                               to_timestamp(access.expires_at)};

    if (!m_token_repo.insert_token(refresh_param) || !m_token_repo.insert_token(access_param))
        throw_auth_error(common::InternalErrorCode::DatabaseOperationFailed, "logout",
                         "failed to revoke token");
}

dto::AuthTokenResponse AuthService::refresh_token(const dto::RefreshTokenRequest& request)
{
    auto ban_dto = m_ban_service.is_banned(request.id, ban::BanType::Login);
    if (ban_dto.has_value())
    {
        LOGW("request_id=%s refresh token failed: user_id=%s is banned",
             common::current_request_id().c_str(), common::current_user_id().c_str());
        Json::Value data;
        using namespace std::chrono;
        data["ban_at"]   = duration_cast<seconds>(ban_dto->ban_at.time_since_epoch()).count();
        data["exp_at"]   = duration_cast<seconds>(ban_dto->exp_at.time_since_epoch()).count();
        data["type"]     = ban_dto->ban_type;
        data["reason"]   = ban_dto->ban_reason;
        data["duration"] = ban_dto->duration;
        throw_auth_error(common::InternalErrorCode::AccountBanned, "refresh_token",
                         "account is banned", data);
    }

    auto refresh    = m_refresh_signer.parse(request.refresh_token);
    auto old_access = m_access_signer.parse(request.access_token);
    if (old_access.token_type != infra::kAccessTokenType ||
        old_access.aud != infra::kUserAudience || !same_session(old_access, refresh))
    {
        LOGW("request_id=%s refresh token failed: access and refresh token binding mismatch",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "refresh_token",
                         "token binding mismatch");
    }

    const std::string old_access_hash = token_hash(m_token_repo, request.access_token);
    if (m_token_repo.exist_token(old_access_hash, infra::kAccessTokenType))
    {
        LOGW("request_id=%s refresh token failed: old access token has been revoked",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "refresh_token",
                         "old access token");
    }

    // 原子吊销旧 refresh：唯一键冲突说明已被并发刷新抢占，直接失败且不签发新 Token
    repository::InsertTokenParams refresh_param{token_hash(m_token_repo, request.refresh_token),
                                                infra::kRefreshTokenType,
                                                to_timestamp(refresh.expires_at)};
    if (!m_token_repo.insert_token(refresh_param))
    {
        LOGW("request_id=%s refresh token failed: refresh token has been revoked",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "refresh_token",
                         "old refresh token");
    }

    // 旧 access 未过期时才需要吊销，已过期自然失效
    if (old_access.expires_at >= unix_now())
    {
        repository::InsertTokenParams access_param{old_access_hash, infra::kAccessTokenType,
                                                   to_timestamp(old_access.expires_at)};
        m_token_repo.insert_token(access_param);
    }

    // 刷新沿用原会话 ID，保持 access 与 refresh 的绑定关系
    const std::string sid = refresh.sid;
    auto new_access = m_access_signer.sign(refresh.sub, infra::kUserRole, infra::kUserAudience, sid,
                                           infra::kAccessTokenType, m_access_ttl_seconds);
    auto new_refresh = m_refresh_signer.sign(refresh.sub, infra::kUserRole, infra::kUserAudience,
                                             sid, infra::kRefreshTokenType, m_refresh_ttl_seconds);

    dto::AuthTokenResponse result;
    result.public_id         = refresh.sub;
    result.access_token      = std::move(new_access.value);
    result.access_token_exp  = new_access.expires_at;
    result.refresh_token     = std::move(new_refresh.value);
    result.refresh_token_exp = new_refresh.expires_at;
    return result;
}

void AuthService::logoff(const dto::LogoffRequest& request)
{
    if (m_token_repo.exist_token(token_hash(m_token_repo, request.refresh_token),
                                 infra::kRefreshTokenType))
    {
        LOGW("request_id=%s logoff failed: refresh token has been revoked",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "logoff", "old refresh token");
    }

    auto refresh = m_refresh_signer.parse(request.refresh_token);
    auto access  = m_access_signer.parse(request.access_token);

    if (refresh.token_type != infra::kRefreshTokenType || refresh.aud != infra::kUserAudience ||
        !same_session(access, refresh))
    {
        LOGW("request_id=%s logoff failed: access and refresh token binding mismatch",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "logoff",
                         "token binding mismatch");
    }

    // 软删除账号：保留账号信息与业务内容关联
    if (!m_account_repo.soft_delete(request.id))
    {
        LOGW("request_id=%s logoff failed: id=%llu", common::current_request_id().c_str(),
             request.id);
        throw_auth_error(common::InternalErrorCode::DatabaseOperationFailed, "logoff",
                         "failed to delete account");
    }

    repository::InsertTokenParams refresh_param{token_hash(m_token_repo, request.refresh_token),
                                                infra::kRefreshTokenType,
                                                to_timestamp(refresh.expires_at)};
    repository::InsertTokenParams access_param{token_hash(m_token_repo, request.access_token),
                                               infra::kAccessTokenType,
                                               to_timestamp(access.expires_at)};

    if (!m_token_repo.insert_token(refresh_param) || !m_token_repo.insert_token(access_param))
        throw_auth_error(common::InternalErrorCode::DatabaseOperationFailed, "logoff",
                         "failed to revoke token");
}

}  // namespace service
