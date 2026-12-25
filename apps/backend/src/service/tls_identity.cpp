#include "service/tls_identity.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/x509_crt.h>

#include "core/logging/log.h"
#include "service/network.h"

namespace soulwarden::backend::service {
namespace {

bool read_file(const std::filesystem::path& path, std::string& content) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    std::ostringstream stream;
    stream << input.rdbuf();
    content = stream.str();
    return !content.empty();
}

bool write_file(const std::filesystem::path& path, const std::string& content) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << content;
    return static_cast<bool>(output);
}

std::vector<std::string> normalize_sans(const std::vector<std::string>& extra) {
    std::vector<std::string> result;
    auto push_unique = [&](const std::string& value) {
        if (value.empty() || value == "0.0.0.0") {
            return;
        }
        if (std::find(result.begin(), result.end(), value) == result.end()) {
            result.push_back(value);
        }
    };
    push_unique("127.0.0.1");
    push_unique("localhost");
    for (const std::string& host : extra) {
        push_unique(host);
    }
    return result;
}

std::string serialize_sans(const std::vector<std::string>& sans) {
    std::string out;
    for (const std::string& entry : sans) {
        out += entry;
        out += '\n';
    }
    return out;
}

bool generate(TlsIdentity& identity, const std::vector<std::string>& sans) {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context random;
    mbedtls_pk_context key;
    mbedtls_x509write_cert certificate;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&random);
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&certificate);

    static constexpr unsigned char kPersonalization[] = "soulwarden-local-identity";
    static constexpr unsigned char kSerial[] = {0x53, 0x4F, 0x55, 0x4C, 0x00, 0x01};
    std::vector<unsigned char> buffer(8192);
    bool ok = mbedtls_ctr_drbg_seed(&random, mbedtls_entropy_func, &entropy, kPersonalization, sizeof(kPersonalization) - 1) == 0
              && mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) == 0
              && mbedtls_rsa_gen_key(mbedtls_pk_rsa(key), mbedtls_ctr_drbg_random, &random, 2048, 65537) == 0;
    if (ok) {
        mbedtls_x509write_crt_set_version(&certificate, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&certificate, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&certificate, &key);
        mbedtls_x509write_crt_set_issuer_key(&certificate, &key);
        ok = mbedtls_x509write_crt_set_subject_name(&certificate, "CN=Soulwarden Local,O=Soulwarden") == 0
             && mbedtls_x509write_crt_set_issuer_name(&certificate, "CN=Soulwarden Local,O=Soulwarden") == 0
             && mbedtls_x509write_crt_set_serial_raw(&certificate, const_cast<unsigned char*>(kSerial), sizeof(kSerial)) == 0
             && mbedtls_x509write_crt_set_validity(&certificate, "20250101000000", "20491231235959") == 0
             && mbedtls_x509write_crt_set_basic_constraints(&certificate, 1, -1) == 0;
    }
    if (ok && !sans.empty()) {
        std::vector<std::array<unsigned char, 4>> ipv4Storage;
        std::vector<std::string> dnsStorage;
        ipv4Storage.reserve(sans.size());
        dnsStorage.reserve(sans.size());
        std::vector<mbedtls_x509_san_list> sanNodes(sans.size());
        for (std::size_t i = 0; i < sans.size(); ++i) {
            std::memset(&sanNodes[i], 0, sizeof(mbedtls_x509_san_list));
            in_addr ipv4{};
            if (inet_pton(AF_INET, sans[i].c_str(), &ipv4) == 1) {
                std::array<unsigned char, 4> bytes{};
                std::memcpy(bytes.data(), &ipv4, 4);
                ipv4Storage.push_back(bytes);
                sanNodes[i].node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
                sanNodes[i].node.san.unstructured_name.p = ipv4Storage.back().data();
                sanNodes[i].node.san.unstructured_name.len = 4;
            } else {
                dnsStorage.push_back(sans[i]);
                sanNodes[i].node.type = MBEDTLS_X509_SAN_DNS_NAME;
                sanNodes[i].node.san.unstructured_name.p =
                    reinterpret_cast<unsigned char*>(dnsStorage.back().data());
                sanNodes[i].node.san.unstructured_name.len = dnsStorage.back().size();
            }
            if (i + 1 < sans.size()) {
                sanNodes[i].next = &sanNodes[i + 1];
            }
        }
        ok = mbedtls_x509write_crt_set_subject_alternative_name(&certificate, sanNodes.data()) == 0;
    }
    if (ok) {
        ok = mbedtls_x509write_crt_pem(&certificate, buffer.data(), buffer.size(), mbedtls_ctr_drbg_random, &random) == 0;
        if (ok) {
            identity.certificatePem = reinterpret_cast<const char*>(buffer.data());
        }
    }
    if (ok) {
        ok = mbedtls_pk_write_key_pem(&key, buffer.data(), buffer.size()) == 0;
        if (ok) {
            identity.privateKeyPem = reinterpret_cast<const char*>(buffer.data());
        }
    }
    mbedtls_x509write_crt_free(&certificate);
    mbedtls_pk_free(&key);
    mbedtls_ctr_drbg_free(&random);
    mbedtls_entropy_free(&entropy);
    return ok;
}

} // namespace

std::vector<std::string> parse_san_list(const std::string& raw) {
    std::vector<std::string> out;
    std::string token;
    auto flush = [&]() {
        std::size_t start = 0;
        while (start < token.size() && (token[start] == ' ' || token[start] == '\t' || token[start] == '\r' || token[start] == '\n')) {
            ++start;
        }
        std::size_t end = token.size();
        while (end > start && (token[end - 1] == ' ' || token[end - 1] == '\t' || token[end - 1] == '\r' || token[end - 1] == '\n')) {
            --end;
        }
        if (end > start) {
            std::string entry = token.substr(start, end - start);
            if (entry != "0.0.0.0" && std::find(out.begin(), out.end(), entry) == out.end()) {
                out.push_back(std::move(entry));
            }
        }
        token.clear();
    };
    for (char ch : raw) {
        if (ch == ',' || ch == ';' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            flush();
        } else {
            token.push_back(ch);
        }
    }
    flush();
    return out;
}

bool load_or_create_identity(const std::string& directory,
                             TlsIdentity& identity,
                             const std::vector<std::string>& sanHosts) {
    const std::filesystem::path root = directory;
    const std::filesystem::path certificatePath = root / "server-cert.pem";
    const std::filesystem::path keyPath = root / "server-key.pem";
    const std::filesystem::path sansPath = root / "server-sans.txt";

    const std::vector<std::string> sans = normalize_sans(sanHosts);
    const std::string desiredSans = serialize_sans(sans);
    const bool hasExtraSan = sans.size() > 2;

    std::string existingSans;
    const bool sansMatch = !hasExtraSan || (read_file(sansPath, existingSans) && existingSans == desiredSans);

    if (sansMatch && read_file(certificatePath, identity.certificatePem) && read_file(keyPath, identity.privateKeyPem)) {
        return true;
    }

    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error) {
        log::write("tls: failed to create %s: %s", root.string().c_str(), error.message().c_str());
        return false;
    }
    if (!generate(identity, sans)) {
        log::write("tls: certificate generation failed");
        return false;
    }
    if (!write_file(certificatePath, identity.certificatePem) || !write_file(keyPath, identity.privateKeyPem)) {
        log::write("tls: failed to write identity to %s", root.string().c_str());
        return false;
    }
    std::error_code permError;
    std::filesystem::permissions(keyPath,
                                 std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace,
                                 permError);
    if (permError) {
        log::write("tls: failed to set 0600 permissions on %s: %s",
                   keyPath.string().c_str(),
                   permError.message().c_str());
    }
    (void)write_file(sansPath, desiredSans);
    log::write("tls: generated local identity in %s (%zu SAN entries)", root.string().c_str(), sans.size());
    return true;
}

} // namespace soulwarden::backend::service
