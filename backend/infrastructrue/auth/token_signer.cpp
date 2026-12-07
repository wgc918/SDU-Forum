#include "auth/token_signer.h"

#include <json/json.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <chrono>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <utility>

#include "codec/base64url.h"
#include "common/errors.h"
#include "utils/utils.h"

namespace infra
{
namespace
{

constexpr char kAlgorithm[] = "HS256";

/// token 相关错误统一以业务异常抛出，内部错误码取自 common/errors.h
[[noreturn]] void throw_token_error(common::InternalErrorCode code, const std::string& operation,
                                    const std::string& internal_message)
{
    throw common::AppException(code, {common::ErrorDomain::Token, operation}, internal_message);
}

std::string base64_url_encode(const std::string& input)
{
    std::string out;
    if (!infra::codec::base64_url_encode(input, out))
        throw_token_error(common::InternalErrorCode::Internal, "sign token",
                          "failed to base64 encode jwt segment");
    return out;
}

std::string compact_json(const Json::Value& value)
{
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    return Json::writeString(builder, value);
}

std::string hmac_sha256(const std::string& secret, const std::string& data)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int  digest_len = 0;

    if (HMAC(EVP_sha256(), secret.data(), static_cast<int>(secret.size()),
             reinterpret_cast<const unsigned char*>(data.data()), data.size(), digest,
             &digest_len) == nullptr)
        throw_token_error(common::InternalErrorCode::Internal, "sign token",
                          "failed to hmac token");

    return std::string(reinterpret_cast<char*>(digest), digest_len);
}

int64_t unix_now()
{
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

bool is_numeric(const Json::Value& value)
{
    return value.isInt() || value.isUInt() || value.isInt64() || value.isUInt64();
}

bool parse_json(const std::string& text, Json::Value& output)
{
    Json::CharReaderBuilder           builder;
    std::string                       errors;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    return reader->parse(text.data(), text.data() + text.size(), &output, &errors);
}

/// JWT 固定为 header.payload.signature 三段，缺段或空段均视为格式错误
struct TokenSegments
{
    std::string header;
    std::string payload;
    std::string signature;
};

TokenSegments split_token(const std::string& token, const std::string& operation)
{
    const std::size_t first_dot = token.find('.');
    if (first_dot == std::string::npos)
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt does not have three segments");

    const std::size_t second_dot = token.find('.', first_dot + 1);
    if (second_dot == std::string::npos || token.find('.', second_dot + 1) != std::string::npos)
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt does not have three segments");

    TokenSegments segments;
    segments.header    = token.substr(0, first_dot);
    segments.payload   = token.substr(first_dot + 1, second_dot - first_dot - 1);
    segments.signature = token.substr(second_dot + 1);

    if (segments.header.empty() || segments.payload.empty() || segments.signature.empty())
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt contains an empty segment");

    return segments;
}

std::string decode_segment(const std::string& segment, const std::string& operation,
                           const char* name)
{
    std::string output;
    if (!infra::codec::base64_url_decode(segment, output))
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          std::string("failed to decode jwt ") + name + " segment");
    return output;
}

std::string optional_string_claim(const Json::Value& payload, const char* key)
{
    const Json::Value& value = payload[key];
    return value.isString() ? value.asString() : std::string();
}

std::string required_string_claim(const Json::Value& payload, const char* key,
                                  const std::string& operation)
{
    const Json::Value& value = payload[key];
    if (!value.isString() || value.asString().empty())
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          std::string("jwt payload has a missing or invalid claim: ") + key);
    return value.asString();
}

TokenPayload to_payload(const Json::Value& payload)
{
    TokenPayload result;
    result.sub        = optional_string_claim(payload, "sub");
    result.issuer     = optional_string_claim(payload, "iss");
    result.role       = optional_string_claim(payload, "role");
    result.aud        = optional_string_claim(payload, "aud");
    result.sid        = optional_string_claim(payload, "sid");
    result.token_type = optional_string_claim(payload, "token_type");
    result.issued_at  = is_numeric(payload["iat"]) ? payload["iat"].asInt64() : 0;
    result.expires_at = is_numeric(payload["exp"]) ? payload["exp"].asInt64() : 0;
    return result;
}

}  // namespace

TokenSigner::TokenSigner(std::string secret, std::string issuer)
    : m_secret(std::move(secret)), m_issuer(std::move(issuer))
{
}

SignedToken TokenSigner::sign(const std::string& sub, const std::string& role,
                              const std::string& aud, const std::string& sid,
                              const std::string& token_type, int64_t ttl_seconds) const
{
    Json::Value header;
    header["alg"] = kAlgorithm;
    header["typ"] = "JWT";

    const int64_t now     = unix_now();
    const int64_t expires = now + ttl_seconds;

    Json::Value payload;
    payload["iss"]        = m_issuer;
    payload["iat"]        = Json::Int64(now);
    payload["exp"]        = Json::Int64(expires);
    payload["sub"]        = sub;
    payload["role"]       = role;
    payload["aud"]        = aud;
    payload["sid"]        = sid;
    payload["token_type"] = token_type;

    std::string unsigned_token =
        base64_url_encode(compact_json(header)) + "." + base64_url_encode(compact_json(payload));

    std::string signature = base64_url_encode(hmac_sha256(m_secret, unsigned_token));

    return SignedToken{unsigned_token + "." + signature, expires};
}

TokenPayload TokenSigner::parse(const std::string& token) const
{
    const std::string   operation = "parse_token";
    const TokenSegments segments  = split_token(token, operation);

    // 仅做解码与解析，不校验签名、issuer 与有效期
    const std::string payload_json = decode_segment(segments.payload, operation, "payload");

    Json::Value payload;
    if (!parse_json(payload_json, payload) || !payload.isObject())
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt payload is not a json object");

    return to_payload(payload);
}

TokenPayload TokenSigner::verify(const std::string& token) const
{
    const std::string   operation = "verify_token";
    const TokenSegments segments  = split_token(token, operation);

    // 先校验签名，签名通过之前不信任任何 payload 内容
    const std::string expected_signature =
        base64_url_encode(hmac_sha256(m_secret, segments.header + "." + segments.payload));

    if (expected_signature.size() != segments.signature.size() ||
        CRYPTO_memcmp(expected_signature.data(), segments.signature.data(),
                      expected_signature.size()) != 0)
    {
        throw_token_error(common::InternalErrorCode::TokenSignatureInvalid, operation,
                          "jwt signature mismatch");
    }

    const std::string header_json  = decode_segment(segments.header, operation, "header");
    const std::string payload_json = decode_segment(segments.payload, operation, "payload");

    Json::Value header;
    if (!parse_json(header_json, header) || !header.isObject())
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt header is not a json object");
    if (!header["alg"].isString() || header["alg"].asString() != kAlgorithm)
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt algorithm is not HS256");

    Json::Value payload;
    if (!parse_json(payload_json, payload) || !payload.isObject())
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt payload is not a json object");

    TokenPayload result;
    result.issuer     = required_string_claim(payload, "iss", operation);
    result.sub        = required_string_claim(payload, "sub", operation);
    result.role       = required_string_claim(payload, "role", operation);
    result.aud        = required_string_claim(payload, "aud", operation);
    result.sid        = required_string_claim(payload, "sid", operation);
    result.token_type = required_string_claim(payload, "token_type", operation);
    result.issued_at  = is_numeric(payload["iat"]) ? payload["iat"].asInt64() : 0;
    result.expires_at = is_numeric(payload["exp"]) ? payload["exp"].asInt64() : 0;

    if (result.issuer != m_issuer)
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt issuer mismatch");

    if (!is_numeric(payload["exp"]))
        throw_token_error(common::InternalErrorCode::TokenMalformed, operation,
                          "jwt payload has a missing or invalid claim: exp");

    if (result.expires_at < unix_now())
        throw_token_error(common::InternalErrorCode::TokenExpired, operation, "jwt has expired");

    return result;
}

std::string make_session_id(const std::string& prefix, const std::size_t len)
{
    std::string str = utils::rand_str(len);
    if (str.empty())
        throw_token_error(common::InternalErrorCode::Internal, "sign token",
                          "make session id failed");
    return prefix + "_" + str;
}

}  // namespace infra
