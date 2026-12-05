#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>


namespace xqb {

// A self-signed certificate and its private key, for the WebUI's HTTPS (ECDSA P-256, which browsers take).
struct Identity {
	std::vector<uint8_t> cert_der;
	std::vector<uint8_t> key_der; // PKCS#8

	// A new identity; nullopt if the RNG or certificate generation failed (error says why).
	static std::optional<Identity> generate(std::string *error = nullptr, const std::string &common_name = "xqbittorrent",
		int days_valid = 20 * 365);
	// An ECDSA P-256 identity, for the GUI's HTTPS (browsers don't take Ed25519; lib/tlsutil "compatible").
	static std::optional<Identity> generate_ecdsa_p256(std::string *error = nullptr,
		const std::string &common_name = "xqbittorrent", int days_valid = 820);
	// Loads cert.pem and key.pem (PEM).
	static std::optional<Identity> from_pem(const std::string &cert_pem, const std::string &key_pem,
		std::string *error = nullptr);

	std::string cert_pem() const;
	std::string key_pem() const;
};

} // namespace xqb
