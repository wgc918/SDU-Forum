#include "services/auth_service.h"

#include <json/json.h>

#include <utility>

#include "auth/token_signer.h"
#include "common/ban_enums.h"
#include "common/errors.h"
#include "config/app_config.h"
#include "log.h"
#include "repositories/account_repository.h"
#include "repositories/token_repository.h"
#include "security/password_hasher.h"
#include "services/admin/ban_service.h"
#include "utils/utils.h"

namespace service
{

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

LoginResult AuthService::login(const std::string& user_id, const std::string& password)
{
    auto account = m_account_repo.find_account_by_user_id(user_id);

    // 账号不存在与密码错误返回同一结果，避免泄露账号是否存在
    bool credentials_valid =
        account.has_value() &&
        infra::verify_password(password, infra::PasswordHash{account->password_hash, account->salt,
                                                             account->iterations});
    if (!credentials_valid)
    {
        LOGW("login failed: user_id=%s", user_id.c_str());
        throw common::AppException(common::ErrorCode::InvalidCredentials,
                                   "user id or password is incorrect");
    }

    auto all_entry = m_ban_service.is_banned(account->id, ban::BanType::All);
    if (all_entry.has_value())

    {
        LOGW("login failed: user_id=%s is banned all", user_id.c_str());
        throw common::AppException(common::ErrorCode::AccountBanned, "account is banned all");
    }

    auto entry = m_ban_service.is_banned(account->id, ban::BanType::Login);
    if (entry.has_value())
    {
        LOGW("login failed: user_id=%s is banned", user_id.c_str());
        throw common::AppException(common::ErrorCode::AccountBanned, "account is banned");
    }

    auto access = m_access_signer.sign(account->public_id, infra::kUserRole, m_access_ttl_seconds);
    auto refresh =
        m_refresh_signer.sign(account->public_id, infra::kUserRole, m_refresh_ttl_seconds);

    LOGI("login succeeded: user_id=%s", user_id.c_str());

    LoginResult result;
    result.public_id         = account->public_id;
    result.access_token      = std::move(access.value);
    result.access_token_exp  = access.expires_at;
    result.refresh_token     = std::move(refresh.value);
    result.refresh_token_exp = refresh.expires_at;
    return result;
}

// 生成对外公开 ID：prefix + '_' + base62
static std::string make_public_id(const std::string& prefix = "usr", size_t rand_len = 20)
{
    if (rand_len < 12 || rand_len > 32)
        throw std::invalid_argument("rand_len must be 12..32");
    return prefix + "_" + utils::rand_str(rand_len);
}

std::string AuthService::signUp(const std::string& user_id, const std::string& passward)
{
    infra::PasswordHash       hash_passward = infra::hash_password(passward);
    repository::AccountRecord account;
    account.public_id     = make_public_id();
    account.salt          = hash_passward.salt;
    account.iterations    = hash_passward.iterations;
    account.password_hash = hash_passward.hash;

    auto old = m_account_repo.find_account_by_user_id(user_id);
    if (old.has_value())
    {
        LOGW("sign up failed: user_id=%s", user_id.c_str());
        throw common::AppException(common::ErrorCode::InvalidParam, "user_id is existed");
    }

    if (!m_account_repo.insert_account_by_user_id(user_id, account))
    {
        LOGW("sign up failed: user_id=%s ,update rows=0", user_id.c_str());
        throw common::AppException(common::ErrorCode::DatabaseError, "failed to create account");
    }
    LOGI("sign up succeed: user_id=%s", user_id.c_str());
    return account.public_id;
}

void AuthService::logout(const std::string& refresh_token, const std::string access_token)
{
    auto token = m_token_repo.find_refresh_token(
        utils::hmac_sha256_base64url(m_token_repo.hash_secret(), refresh_token));
    if (token)
        throw common::AppException(common::ErrorCode::Unauthorized, "old refresh token");
    auto payload = m_refresh_signer.verify(refresh_token);
    if (!payload)
        throw common::AppException(common::ErrorCode::Unauthorized,
                                   "invalid or expired refresh token");

    repository::TokenRecord refresh_token_recd;
    repository::TokenRecord access_token_recd;
    refresh_token_recd.token_hash =
        utils::hmac_sha256_base64url(m_token_repo.hash_secret(), refresh_token);
    refresh_token_recd.exp_at = payload->expires_at;
    access_token_recd.token_hash =
        utils::hmac_sha256_base64url(m_token_repo.hash_secret(), access_token);
    access_token_recd.exp_at =
        0;  // access_token 不存数据库供审计，仅缓存供吊销判断，缓存ttl默认为原ttl

    if (!m_token_repo.insert_refresh_token(refresh_token_recd) ||
        !m_token_repo.insert_access_token(access_token_recd))
        throw common::AppException(common::ErrorCode::DatabaseError, "failed to revoke token");
}

LoginResult AuthService::refresh_token(const std::string& refresh_token,
                                       const std::string& access_token, bool refreshing)
{
    // 先判断 refresh_token 是否已被吊销(已在中间件判断)
    // auto token = m_token_repo.find_refresh_token(
    //     utils::hmac_sha256_base64url(m_token_repo.hash_secret(), refresh_token));
    // if (token)
    //     throw common::AppException(common::ErrorCode::Unauthorized, "old refresh token");

    auto payload = m_refresh_signer.verify(refresh_token);
    if (!payload)
        throw common::AppException(common::ErrorCode::Unauthorized,
                                   "invalid or expired refresh token");

    auto account = m_account_repo.find_account_by_public_id(payload->sub);
    auto entry   = m_ban_service.is_banned(account->id, ban::BanType::Login);
    if (entry.has_value())
    {
        LOGW("refresh token failed: user_id=%s is banned", account->user_id.c_str());
        throw common::AppException(common::ErrorCode::AccountBanned, "account is banned");
    }

    LoginResult result;
    if (refreshing)
    {
        infra::SignedToken new_refresh_token =
            m_refresh_signer.sign(payload->sub, infra::kUserRole, m_refresh_ttl_seconds);
        repository::TokenRecord refresh_token_record;
        refresh_token_record.token_hash =
            utils::hmac_sha256_base64url(m_token_repo.hash_secret(), refresh_token);
        refresh_token_record.exp_at = new_refresh_token.expires_at;
        // 吊销旧token
        m_token_repo.insert_refresh_token(refresh_token_record);

        result.public_id         = payload->sub;
        result.refresh_token     = new_refresh_token.value;
        result.refresh_token_exp = new_refresh_token.expires_at;
    }

    infra::SignedToken new_access_token =
        m_access_signer.sign(payload->sub, infra::kUserRole, m_access_ttl_seconds);
    repository::TokenRecord access_token_record;
    access_token_record.token_hash =
        utils::hmac_sha256_base64url(m_token_repo.hash_secret(), access_token);
    access_token_record.exp_at = new_access_token.expires_at;
    // 吊销旧token
    m_token_repo.insert_access_token(access_token_record);

    result.access_token     = new_access_token.value;
    result.access_token_exp = new_access_token.expires_at;
    return result;
}

void AuthService::logoff(const std::string& public_id, const std::string& refresh_token,
                         const std::string access_token)
{
    auto token = m_token_repo.find_refresh_token(
        utils::hmac_sha256_base64url(m_token_repo.hash_secret(), refresh_token));
    if (token)
        throw common::AppException(common::ErrorCode::Unauthorized, "old refresh token");

    auto payload = m_refresh_signer.verify(refresh_token);
    if (!payload)
        throw common::AppException(common::ErrorCode::Unauthorized,
                                   "invalid or expired refresh token");

    repository::TokenRecord refresh_token_recd;
    repository::TokenRecord access_token_recd;
    refresh_token_recd.token_hash =
        utils::hmac_sha256_base64url(m_token_repo.hash_secret(), refresh_token);
    refresh_token_recd.exp_at = payload->expires_at;
    access_token_recd.token_hash =
        utils::hmac_sha256_base64url(m_token_repo.hash_secret(), access_token);
    access_token_recd.exp_at = 0;

    if (!m_account_repo.delete_account_by_public_id(public_id) ||
        !m_token_repo.insert_refresh_token(refresh_token_recd) ||
        !m_token_repo.insert_access_token(access_token_recd))
        throw common::AppException(common::ErrorCode::DatabaseError, "failed to delete account");
}
}  // namespace service
