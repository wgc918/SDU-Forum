#include "user_ban_module.h"

#include "routes/routes.h"

namespace app::modules
{
UserBanModule::UserBanModule(repository::BlacklistRepository& blacklist_repo)
    : m_service(blacklist_repo), m_controller(m_service)
{
}

void UserBanModule::register_routes(drogon::HttpAppFramework& app)
{
    routes::register_user_ban_routes(app, m_controller);
}

}  // namespace app::modules
