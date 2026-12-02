#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/errors.h"
#include "utils/utils.h"

namespace common
{
/// 一次请求的上下文，在中间件中注入
struct RequestContext
{
    std::string request_id;      // 请求id
    std::string user_id;         // 用户id,如果是管理端请求则表示 admin_id
    std::string public_id;       // 用户端对外id,如果是管理端请求则无效
    std::string role;            // 角色，用于区分管理端和用户端
    uint64_t    account_id = 0;  // 用户端账号id,如果是管理端请求则无效
};

inline thread_local RequestContext request_ctx;

inline std::string current_request_id()
{
    return request_ctx.request_id;
}

inline std::string current_user_id()
{
    return request_ctx.user_id;
}

inline std::string current_admin_id()
{
    return request_ctx.user_id;
}

inline std::string current_public_id()
{
    return request_ctx.public_id;
}

inline std::string current_role()
{
    return request_ctx.role;
}

inline std::string make_request_id(const std::string prefix = "req", const std::size_t len = 20)
{
    std::string str = utils::rand_str(len);
    if (str.empty())
        throw common::AppException(InternalErrorCode::Internal,
                                   {ErrorDomain::Common, "make request id"},
                                   "make request id failed");
    return prefix + "_" + str;
}
}  // namespace common