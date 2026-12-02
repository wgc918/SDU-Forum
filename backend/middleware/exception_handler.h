#pragma once

#include <drogon/drogon.h>

#include <functional>
#include <typeinfo>

#include "common/api_response.h"
#include "common/errors.h"
#include "log.h"

namespace middleware
{

/// 安装全局异常处理器：业务异常转 JSON 错误响应，未知异常统一 500 且不暴露内部细节
inline void install_exception_handler()
{
    drogon::app().setExceptionHandler(
        [](const std::exception& ex, const drogon::HttpRequestPtr& req,
           std::function<void(const drogon::HttpResponsePtr&)>&& callback)
        {
            const auto path       = req->path();
            const auto request_id = req->getHeader("X-Request-ID");

            if (const auto* app_error = dynamic_cast<const common::AppException*>(&ex))
            {
                LOGW(
                    "handled application exception: "
                    "request_id=%s path=%s domain=%s operation=%s "
                    "internal_code=%d error_code=%s message=%s",
                    request_id.empty() ? "-" : request_id.c_str(), path.c_str(),
                    common::error_domain_name(app_error->domain()),
                    app_error->operation().empty() ? "-" : app_error->operation().c_str(),
                    static_cast<int>(app_error->internal_code()),
                    common::error_code_name(app_error->code()), ex.what());

                callback(common::error_response(app_error->code(), app_error->message(),
                                                app_error->details()));
                return;
            }

            LOGE(
                "unhandled exception: "
                "request_id=%s path=%s exception_type=%s message=%s",
                request_id.empty() ? "-" : request_id.c_str(), path.c_str(), typeid(ex).name(),
                ex.what());
            callback(common::error_response(common::ErrorCode::InternalError,
                                            common::to_message(common::ErrorCode::InternalError)));
        });
}

}  // namespace middleware
