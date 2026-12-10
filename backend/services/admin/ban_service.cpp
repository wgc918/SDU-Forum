
#include "ban_service.h"

#include <chrono>
#include <optional>

#include "common/ban_enums.h"

namespace admin::service
{

BanService::BanService(repository::BlacklistRepository& blacklist_repo)
    : m_blacklist_repo(blacklist_repo)
{
}

std::optional<dto::BanDto> BanService::is_banned(uint64_t account_id, ban::BanType type) const
{
    auto record = m_blacklist_repo.find_active_ban(account_id, type);
    if (!record)
        return std::nullopt;

    dto::BanDto dto;
    dto.ban_type   = ban::BanTypeDisplayText(type);
    dto.ban_at     = record->unbanned_at;
    dto.exp_at     = record->expire_at;
    dto.ban_reason = record->reason;
    using namespace std::chrono;
    dto.duration = duration_cast<hours>(dto.exp_at - dto.ban_at).count();
    
    return dto;
}

}  // namespace admin::service