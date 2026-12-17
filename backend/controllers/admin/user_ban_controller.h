#pragma once

#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>

#include <cstdint>
#include <functional>

namespace admin::service
{
class UserBanService;
}

namespace admin::controller
{

/// HTTP 适配层：解析请求、参数校验、调用 Service、返回统一响应
class UserBanController
{
public:
    explicit UserBanController(admin::service::UserBanService& user_ban_service);

    /// 封禁用户
    void ban(const drogon::HttpRequestPtr&                         req,
             std::function<void(const drogon::HttpResponsePtr&)>&& callback,
             const uint64_t                                        account_id);

    /// 解除封禁
    void unban(const drogon::HttpRequestPtr&                         req,
               std::function<void(const drogon::HttpResponsePtr&)>&& callback,
               const uint64_t                                        account_id);

    /// 查询指定用户的封禁历史
    void get_history(const drogon::HttpRequestPtr&                         req,
                     std::function<void(const drogon::HttpResponsePtr&)>&& callback,
                     const uint64_t                                        account_id);

    /// 按条件分页查询黑名单
    void get_blacklist(const drogon::HttpRequestPtr&                         req,
                       std::function<void(const drogon::HttpResponsePtr&)>&& callback);

private:
    admin::service::UserBanService& m_service;
};
}  // namespace admin::controller
