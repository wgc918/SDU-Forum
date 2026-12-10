#include "middleware/auth_middleware.h"

#include <drogon/HttpRequest.h>
#include <drogon/drogon_callbacks.h>

#include <cctype>
#include <optional>
#include <utility>

#include "auth/token_signer.h"
#include "common/api_response.h"
#include "common/ban_enums.h"
#include "common/errors.h"
#include "common/request_context.h"
#include "config/app_config.h"
#include "log.h"
#include "repositories/account_repository.h"
#include "repositories/token_repository.h"
#include "services/admin/ban_service.h"
#include "utils/utils.h"

namespace middleware
{

AuthMiddleware::AuthMiddleware(const infra::JwtConfig&        config,
                               repository::TokenRepository&   token_repo,
                               repository::AccountRepository& account_repo,
                               admin::service::BanService& ban_service, bool is_access)
    : m_refresh_signer(config.refresh_secret, config.issuer),
      m_access_signer(config.access_secret, config.issuer),
      m_token_repo(token_repo),
      m_account_repo(account_repo),
      m_ban_service(ban_service),
      m_is_access(is_access)
{
}

void AuthMiddleware::invoke(const drogon::HttpRequestPtr&    req,
                            drogon::MiddlewareNextCallback&& next_cb,
                            drogon::MiddlewareCallback&&     mcb)
{
    utils::BearerError bearer_error = utils::BearerError::None;
    auto               token = utils::parse_bearer(req->getHeader("authorization"), &bearer_error);
    if (!token)
    {
        LOGW("request_id=%s auth failed: reason=%s path=%s", common::current_request_id().c_str(),
             utils::bearer_error_message(bearer_error), req->path().c_str());
        mcb(common::error_response(common::ErrorCode::Unauthorized,
                                   utils::bearer_error_message(bearer_error)));
        return;
    }

    infra::TokenPayload payload;
    if (m_is_access)
    {
        if (m_token_repo.exist_token(
                utils::hmac_sha256_base64url(m_token_repo.hash_secret(), *token),
                infra::kAccessTokenType))
        {
            LOGW("request_id=%s old access token: path=%s", common::current_request_id().c_str(),
                 req->path().c_str());
            mcb(common::error_response(common::ErrorCode::Unauthorized, "the access token is old"));
            return;
        }
        payload = m_access_signer.verify(*token);
        if (payload.token_type != infra::kAccessTokenType || payload.aud != infra::kUserAudience)
        {
            mcb(common::error_response(common::ErrorCode::Unauthorized, "invalid access token"));
            return;
        }
    }
    else
    {
        if (m_token_repo.exist_token(
                utils::hmac_sha256_base64url(m_token_repo.hash_secret(), *token),
                infra::kRefreshTokenType))
        {
            LOGW("request_id=%s old refresh token: path=%s", common::current_request_id().c_str(),
                 req->path().c_str());
            mcb(common::error_response(common::ErrorCode::Unauthorized,
                                       "the refresh token is old"));
            return;
        }
        payload = m_refresh_signer.verify(*token);
        if (payload.token_type != infra::kRefreshTokenType || payload.aud != infra::kUserAudience)
        {
            mcb(common::error_response(common::ErrorCode::Unauthorized, "invalid refresh token"));
            return;
        }
    }

    auto account = m_account_repo.find_by_public_id(payload.sub);
    if (!account)
    {
        LOGW("request_id=%s token subject not found: path=%s", common::current_request_id().c_str(),
             req->path().c_str());
        mcb(common::error_response(common::ErrorCode::Unauthorized, "account not found"));
        return;
    }

    auto ban_dto = m_ban_service.is_banned(account->id, ban::BanType::All);
    if (ban_dto.has_value())
    {
        LOGW("request_id=%s account is banned all: user_id=%s",
             common::current_request_id().c_str(), account->user_id.c_str());
        Json::Value data;
        using namespace std::chrono;
        data["ban_at"]   = duration_cast<seconds>(ban_dto->ban_at.time_since_epoch()).count();
        data["exp_at"]   = duration_cast<seconds>(ban_dto->exp_at.time_since_epoch()).count();
        data["type"]     = ban_dto->ban_type;
        data["reason"]   = ban_dto->ban_reason;
        data["duration"] = ban_dto->duration;
        mcb(common::error_response(common::ErrorCode::AccountBanned, "account is banned all",
                                   data));
        return;
    }

    /// request_id 已由 registerPreRoutingAdvice 统一注入
    common::request_ctx.account_id = account->id;
    common::request_ctx.user_id    = account->user_id;
    common::request_ctx.role       = payload.role;
    common::request_ctx.public_id  = payload.sub;

    next_cb(std::move(mcb));
}

AccessAuthMiddleware::AccessAuthMiddleware(const infra::JwtConfig&        config,
                                           repository::TokenRepository&   token_repo,
                                           repository::AccountRepository& account_repo,
                                           admin::service::BanService&    ban_service)
    : AuthMiddleware(config, token_repo, account_repo, ban_service, true)
{
}

void AccessAuthMiddleware::invoke(const drogon::HttpRequestPtr&    req,
                                  drogon::MiddlewareNextCallback&& next_cb,
                                  drogon::MiddlewareCallback&&     mcb)
{
    AuthMiddleware::invoke(req, std::move(next_cb), std::move(mcb));
}

RefreshAuthMiddleware::RefreshAuthMiddleware(const infra::JwtConfig&        config,
                                             repository::TokenRepository&   token_repo,
                                             repository::AccountRepository& account_repo,
                                             admin::service::BanService&    ban_service)
    : AuthMiddleware(config, token_repo, account_repo, ban_service, false)
{
}

void RefreshAuthMiddleware::invoke(const drogon::HttpRequestPtr&    req,
                                   drogon::MiddlewareNextCallback&& next_cb,
                                   drogon::MiddlewareCallback&&     mcb)
{
    AuthMiddleware::invoke(req, std::move(next_cb), std::move(mcb));
}

}  // namespace middleware
