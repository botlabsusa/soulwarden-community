#pragma once

#include <string>
#include <vector>

namespace soulwarden::backend::service {

struct TlsIdentity {
    std::string certificatePem;
    std::string privateKeyPem;
};

/**
 * Loads the persistent local certificate and private key from directory, or creates them on the
 * first run. When sanHosts is non-empty, those hosts/IPs are added to the certificate's Subject
 * Alternative Name extension alongside 127.0.0.1 and localhost (regenerating if the SAN list
 * changed since the certificate was written).
 */
/**
 * Splits a comma-, semicolon-, or whitespace-separated list of TLS Subject Alternative Names
 * (IPv4 addresses or DNS hostnames), trimming whitespace and ignoring empty entries or 0.0.0.0.
 */
std::vector<std::string> parse_san_list(const std::string& raw);

bool load_or_create_identity(const std::string& directory,
                             TlsIdentity& identity,
                             const std::vector<std::string>& sanHosts = {});

} // namespace soulwarden::backend::service
