#pragma once

#include <cstdint>
#include <string>

namespace infra
{

struct SignedToken
{
    std::string value;
    int64_t     expires_at;  // Unix 秒
};

// 放在这里不是很好，但是先放这了
constexpr char kUserRole[]  = "sduforum_user";
constexpr char kAdminRole[] = "sduforum_admin";

struct TokenPayload
{
    std::string sub;
    std::string issuer;
    std::string role;
    std::string aud;
    std::string sid;
    std::string token_type;
    int64_t     issued_at  = 0;
    int64_t     expires_at = 0;
};

/// HS256 JWT 签发/校验器：access token 与 refresh token 各持有一个实例（密钥不同）
class TokenSigner
{
public:
    TokenSigner(std::string secret, std::string issuer);

    SignedToken sign(const std::string& sub, const std::string& role, const std::string& aud,
                     const std::string& sid, const std::string& token_type,
                     int64_t ttl_seconds) const;

    /// 只解析 token（base64url 解码 + JSON 解析），不校验签名、issuer 与有效期。
    /// 解析失败抛出 common::AppException（内部错误码 TokenMalformed）。
    /// 返回值不可用于鉴权，仅用于读取 token 中的非敏感字段。
    TokenPayload parse(const std::string& token) const;

    /// 校验签名、issuer 与有效期；失败抛出 common::AppException。
    /// 内部错误码：TokenMalformed / TokenSignatureInvalid / TokenExpired（见 common/errors.h）。
    TokenPayload verify(const std::string& token) const;

private:
    std::string m_secret;
    std::string m_issuer;
};

}  // namespace infra
