#include "services/admin/auth_service.h"

#include <utility>

#include "auth/token_signer.h"
#include "common/errors.h"
#include "common/request_context.h"
#include "config/app_config.h"
#include "log.h"
#include "repositories/admin_account_repository.h"
#include "repositories/token_repository.h"
#include "security/password_hasher.h"
#include "services/services.h"
#include "utils/utils.h"

namespace admin::service
{
namespace
{

std::string token_hash(const repository::TokenRepository& token_repo, const std::string& token)
{
    return utils::hmac_sha256_base64url(token_repo.hash_secret(), token);
}

/// 双 Token 绑定关系：access 与 refresh 的 sub、sid 必须一致
bool same_session(const infra::TokenPayload& access, const infra::TokenPayload& refresh)
{
    return access.sub == refresh.sub && access.sid == refresh.sid;
}

[[noreturn]] void throw_auth_error(common::InternalErrorCode code, const char* operation,
                                   const std::string& message)
{
    throw common::AppException(code, {common::ErrorDomain::AdminAuth, operation}, message);
}

}  // namespace

AdminAuthService::AdminAuthService(repository::AdminAccountRepository& account_repo,
                                   repository::TokenRepository&        token_repo,
                                   const infra::JwtConfig&             jwt_config)
    : m_admin_account_repo(account_repo),
      m_token_repo(token_repo),
      m_access_signer(jwt_config.admin_access_secret, jwt_config.issuer),
      m_refresh_signer(jwt_config.admin_refresh_secret, jwt_config.issuer),
      m_access_ttl_seconds(jwt_config.access_token_ttl_seconds()),
      m_refresh_ttl_seconds(jwt_config.refresh_token_ttl_seconds())
{
}

dto::AuthTokenResponse AdminAuthService::login(const dto::LoginRequest& request)
{
    auto account = m_admin_account_repo.find_by_admin_id(request.admin_id);

    // 账号不存在与密码错误返回同一结果，避免泄露账号是否存在
    bool credentials_valid =
        account.has_value() &&
        infra::verify_password(
            request.password,
            infra::PasswordHash{account->credential.hash, account->credential.salt,
                                static_cast<int>(account->credential.iterations)});
    if (!credentials_valid)
    {
        LOGW("request_id=%s admin login failed: admin_id=%s", common::current_request_id().c_str(),
             request.admin_id.c_str());
        throw_auth_error(common::InternalErrorCode::InvalidCredentials, "login",
                         "admin id or password is incorrect");
    }

    // 登录时生成会话 ID，access 与 refresh 共用；刷新时沿用
    const std::string sid = infra::make_session_id();
    auto access = m_access_signer.sign(account->admin_id, infra::kAdminRole, infra::kAdminAudience,
                                       sid, infra::kAccessTokenType, m_access_ttl_seconds);
    auto refresh =
        m_refresh_signer.sign(account->admin_id, infra::kAdminRole, infra::kAdminAudience, sid,
                              infra::kRefreshTokenType, m_refresh_ttl_seconds);

    LOGI("request_id=%s admin login succeeded: admin_id=%s", common::current_request_id().c_str(),
         request.admin_id.c_str());

    dto::AuthTokenResponse result;
    result.admin_id          = account->admin_id;
    result.access_token      = std::move(access.value);
    result.access_token_exp  = access.expires_at;
    result.refresh_token     = std::move(refresh.value);
    result.refresh_token_exp = refresh.expires_at;
    return result;
}

void AdminAuthService::logout(const dto::LogoutRequest& request)
{
    auto refresh = m_refresh_signer.parse(request.refresh_token);
    auto access  = m_access_signer.parse(request.access_token);

    if (refresh.token_type != infra::kRefreshTokenType || refresh.aud != infra::kAdminAudience ||
        !same_session(access, refresh))
    {
        LOGW("request_id=%s admin logout failed: access and refresh token binding mismatch",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "logout",
                         "token binding mismatch");
    }

    repository::InsertTokenParams refresh_param{token_hash(m_token_repo, request.refresh_token),
                                                infra::kRefreshTokenType,
                                                ::service::to_timestamp(refresh.expires_at)};
    repository::InsertTokenParams access_param{token_hash(m_token_repo, request.access_token),
                                               infra::kAccessTokenType,
                                               ::service::to_timestamp(access.expires_at)};

    if (!m_token_repo.insert_token(refresh_param) || !m_token_repo.insert_token(access_param))
        throw_auth_error(common::InternalErrorCode::DatabaseOperationFailed, "logout",
                         "failed to revoke token");
}

dto::AuthTokenResponse AdminAuthService::refresh_token(const dto::RefreshTokenRequest& request)
{
    auto refresh    = m_refresh_signer.parse(request.refresh_token);
    auto old_access = m_access_signer.parse(request.access_token);
    if (old_access.token_type != infra::kAccessTokenType ||
        old_access.aud != infra::kAdminAudience || !same_session(old_access, refresh))
    {
        LOGW("request_id=%s admin refresh token failed: access and refresh token binding mismatch",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "refresh_token",
                         "token binding mismatch");
    }

    const std::string old_access_hash = token_hash(m_token_repo, request.access_token);
    if (m_token_repo.exist_token(old_access_hash, infra::kAccessTokenType))
    {
        LOGW("request_id=%s admin refresh token failed: old access token has been revoked",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "refresh_token",
                         "old access token");
    }

    // 原子吊销旧 refresh：唯一键冲突说明已被并发刷新抢占，直接失败且不签发新 Token
    repository::InsertTokenParams refresh_param{token_hash(m_token_repo, request.refresh_token),
                                                infra::kRefreshTokenType,
                                                ::service::to_timestamp(refresh.expires_at)};
    if (!m_token_repo.insert_token(refresh_param))
    {
        LOGW("request_id=%s admin refresh token failed: refresh token has been revoked",
             common::current_request_id().c_str());
        throw_auth_error(common::InternalErrorCode::Unauthorized, "refresh_token",
                         "old refresh token");
    }

    // 旧 access 未过期时才需要吊销，已过期自然失效
    if (old_access.expires_at >= ::service::unix_now())
    {
        repository::InsertTokenParams access_param{old_access_hash, infra::kAccessTokenType,
                                                   ::service::to_timestamp(old_access.expires_at)};
        m_token_repo.insert_token(access_param);
    }

    // 刷新沿用原会话 ID，保持 access 与 refresh 的绑定关系
    const std::string sid = refresh.sid;
    auto new_refresh = m_refresh_signer.sign(refresh.sub, infra::kAdminRole, infra::kAdminAudience,
                                             sid, infra::kRefreshTokenType, m_refresh_ttl_seconds);
    auto new_access  = m_access_signer.sign(refresh.sub, infra::kAdminRole, infra::kAdminAudience,
                                            sid, infra::kAccessTokenType, m_access_ttl_seconds);
    dto::AuthTokenResponse result;
    result.admin_id          = refresh.sub;
    result.refresh_token     = std::move(new_refresh.value);
    result.refresh_token_exp = new_refresh.expires_at;
    result.access_token      = std::move(new_access.value);
    result.access_token_exp  = new_access.expires_at;
    return result;
}

}  // namespace admin::service
