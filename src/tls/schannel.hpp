#pragma once
// `d3sanctuary tls` (Windows): the TLS front for the login server, through the
// system's SChannel. The retail PC client connects to 127.0.0.1:1119 with TLS
// and the login server speaks plain WebSocket, so this forwards
//
//     client --TLS--> 127.0.0.1:1119 --plain--> login server
//
// The certificate is self-signed and made on the player's computer: its key is
// kept in the user's key storage under a fixed name, and the certificate in the
// data folder. Neither is ever committed. The guarded launcher relaxes the
// client's certificate check, so nothing changes in the client.
#ifdef _WIN32
#include "../play/process.hpp"
#define SECURITY_WIN32
#include <wincrypt.h>
#include <ncrypt.h>
#include <schannel.h>
#include <security.h>
#include <sspi.h>
#include <atomic>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>

namespace sanctuary::tls {

namespace fs = std::filesystem;
using play::Socket;

struct Options {
    uint16_t listen = 1119, forward = 11190;
    uint32_t host = INADDR_LOOPBACK;  // Where to listen: this computer, or a private address of it.
    fs::path certdir;
};

inline const wchar_t kKeyName[] = L"D3Sanctuary loopback TLS";
constexpr int kCertDays = 30;

class Error : public std::runtime_error {
public:
    explicit Error(const std::string& what, long code = 0)
        : std::runtime_error(what + (code ? " (0x" + hex(code) + ")" : "")) {}

private:
    static std::string hex(long code) {
        char text[16];
        std::snprintf(text, sizeof text, "%08lx", static_cast<unsigned long>(code));
        return text;
    }
};

inline std::mutex& log_lock() {
    static std::mutex lock;
    return lock;
}

inline void log(const std::string& text) {
    std::lock_guard<std::mutex> hold(log_lock());
    std::cout << "tls_front: " << text << std::endl;
}

// The RSA key, made once and kept in the user's software key storage.
inline NCRYPT_KEY_HANDLE open_key() {
    NCRYPT_PROV_HANDLE provider = 0;
    SECURITY_STATUS status = NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0);
    if (status != ERROR_SUCCESS) throw Error("cannot open the key storage", status);
    NCRYPT_KEY_HANDLE key = 0;
    status = NCryptOpenKey(provider, &key, kKeyName, 0, 0);
    if (status != ERROR_SUCCESS) {
        status = NCryptCreatePersistedKey(provider, &key, NCRYPT_RSA_ALGORITHM, kKeyName, 0, 0);
        if (status != ERROR_SUCCESS) {
            NCryptFreeObject(provider);
            throw Error("cannot make the key", status);
        }
        DWORD length = 2048;
        NCryptSetProperty(key, NCRYPT_LENGTH_PROPERTY, reinterpret_cast<PBYTE>(&length), sizeof length, 0);
        status = NCryptFinalizeKey(key, 0);
        if (status != ERROR_SUCCESS) {
            NCryptFreeObject(key);
            NCryptFreeObject(provider);
            throw Error("cannot make the key", status);
        }
    }
    NCryptFreeObject(provider);
    return key;
}

inline CRYPT_KEY_PROV_INFO key_info() {
    CRYPT_KEY_PROV_INFO info{};
    info.pwszContainerName = const_cast<wchar_t*>(kKeyName);
    info.pwszProvName = const_cast<wchar_t*>(MS_KEY_STORAGE_PROVIDER);
    return info;
}

inline std::vector<BYTE> encode(LPCSTR type, const void* value) {
    DWORD size = 0;
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, type, value, 0, nullptr, nullptr, &size))
        throw Error("cannot encode the certificate", static_cast<long>(GetLastError()));
    std::vector<BYTE> out(size);
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, type, value, 0, nullptr, out.data(), &size))
        throw Error("cannot encode the certificate", static_cast<long>(GetLastError()));
    out.resize(size);
    return out;
}

// A new self-signed certificate for the Battle.net names the client asks for.
inline PCCERT_CONTEXT make_certificate(NCRYPT_KEY_HANDLE key) {
    DWORD size = 0;
    const wchar_t* subject = L"CN=local-test";
    if (!CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, nullptr, nullptr, &size, nullptr))
        throw Error("cannot name the certificate", static_cast<long>(GetLastError()));
    std::vector<BYTE> name(size);
    if (!CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, nullptr, name.data(), &size, nullptr))
        throw Error("cannot name the certificate", static_cast<long>(GetLastError()));
    CERT_NAME_BLOB subject_blob{size, name.data()};

    wchar_t us[] = L"us.actual.battle.net", eu[] = L"eu.actual.battle.net", kr[] = L"kr.actual.battle.net";
    BYTE loopback[] = {127, 0, 0, 1};
    CERT_ALT_NAME_ENTRY entries[4]{};
    wchar_t* hosts[] = {us, eu, kr};
    for (int i = 0; i < 3; ++i) {
        entries[i].dwAltNameChoice = CERT_ALT_NAME_DNS_NAME;
        entries[i].pwszDNSName = hosts[i];
    }
    entries[3].dwAltNameChoice = CERT_ALT_NAME_IP_ADDRESS;
    entries[3].IPAddress = {sizeof loopback, loopback};
    CERT_ALT_NAME_INFO names{4, entries};
    auto alternate = encode(X509_ALTERNATE_NAME, &names);
    char oid[] = szOID_SUBJECT_ALT_NAME2;
    CERT_EXTENSION extension{oid, FALSE, {static_cast<DWORD>(alternate.size()), alternate.data()}};
    CERT_EXTENSIONS extensions{1, &extension};

    char algorithm[] = szOID_RSA_SHA256RSA;
    CRYPT_ALGORITHM_IDENTIFIER signature{algorithm, {}};
    SYSTEMTIME start, end;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER t{{now.dwLowDateTime, now.dwHighDateTime}};
    t.QuadPart -= 3600ULL * 10000000ULL;  // An hour back, for clock differences.
    FILETIME from{t.LowPart, t.HighPart};
    t.QuadPart += (kCertDays * 86400ULL + 3600ULL) * 10000000ULL;
    FILETIME to{t.LowPart, t.HighPart};
    FileTimeToSystemTime(&from, &start);
    FileTimeToSystemTime(&to, &end);
    auto info = key_info();
    PCCERT_CONTEXT cert = CertCreateSelfSignCertificate(key, &subject_blob, 0, &info, &signature, &start, &end,
                                                        &extensions);
    if (!cert) throw Error("cannot make the certificate", static_cast<long>(GetLastError()));
    return cert;
}

// The certificate in certdir, made again when missing, near its end or not
// for the current key.
inline PCCERT_CONTEXT certificate(const fs::path& certdir) {
    fs::create_directories(certdir);
    const auto file = certdir / "server.cer";
    NCRYPT_KEY_HANDLE key = open_key();
    PCCERT_CONTEXT cert = nullptr;
    {
        std::ifstream in(file, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!bytes.empty())
            cert = CertCreateCertificateContext(X509_ASN_ENCODING, reinterpret_cast<const BYTE*>(bytes.data()),
                                                static_cast<DWORD>(bytes.size()));
    }
    if (cert) {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER soon{{now.dwLowDateTime, now.dwHighDateTime}};
        soon.QuadPart += 5ULL * 86400ULL * 10000000ULL;
        FILETIME limit{soon.LowPart, soon.HighPart};
        DWORD size = 0;
        bool matches = false;
        if (CryptExportPublicKeyInfo(key, 0, X509_ASN_ENCODING, nullptr, &size)) {
            std::vector<BYTE> buffer(size);
            auto* info = reinterpret_cast<CERT_PUBLIC_KEY_INFO*>(buffer.data());
            matches = CryptExportPublicKeyInfo(key, 0, X509_ASN_ENCODING, info, &size) &&
                      CertComparePublicKeyInfo(X509_ASN_ENCODING, info, &cert->pCertInfo->SubjectPublicKeyInfo);
        }
        if (!matches || CompareFileTime(&cert->pCertInfo->NotAfter, &limit) < 0) {
            CertFreeCertificateContext(cert);
            cert = nullptr;
        }
    }
    if (!cert) {
        cert = make_certificate(key);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(cert->pbCertEncoded), cert->cbCertEncoded);
    } else {
        auto info = key_info();
        if (!CertSetCertificateContextProperty(cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &info))
            throw Error("cannot attach the key", static_cast<long>(GetLastError()));
    }
    NCryptFreeObject(key);
    return cert;
}

class Credentials {
public:
    explicit Credentials(PCCERT_CONTEXT cert) {
        SCHANNEL_CRED cred{};
        cred.dwVersion = SCHANNEL_CRED_VERSION;
        cred.cCreds = 1;
        cred.paCred = &cert;
        cred.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        cred.dwFlags = SCH_USE_STRONG_CRYPTO;
        TimeStamp expiry;
        const auto status = AcquireCredentialsHandleW(nullptr, const_cast<wchar_t*>(UNISP_NAME_W), SECPKG_CRED_INBOUND,
                                                      nullptr, &cred, nullptr, nullptr, &handle, &expiry);
        if (status != SEC_E_OK) throw Error("cannot use the certificate", status);
    }
    ~Credentials() { FreeCredentialsHandle(&handle); }
    Credentials(const Credentials&) = delete;
    Credentials& operator=(const Credentials&) = delete;

    CredHandle handle{};
};

inline bool send_all(Socket s, const char* data, size_t size) {
    while (size) {
        const int n = ::send(s, data, static_cast<int>(std::min<size_t>(size, 1 << 20)), 0);
        if (n <= 0) return false;
        data += n;
        size -= static_cast<size_t>(n);
    }
    return true;
}

// One client: the handshake, then a thread for each direction.
class Connection {
public:
    Connection(Socket client, Credentials& credentials, uint16_t forward)
        : client_(client), credentials_(credentials), forward_(forward) {}

    ~Connection() {
        if (has_context_) DeleteSecurityContext(&context_);
        play::close_socket(client_);
    }

    void run() {
        if (!handshake()) return;
        const Socket back = socket(AF_INET, SOCK_STREAM, 0);
        const auto address = play::loopback(forward_);
        if (!play::valid(back) || connect(back, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
            log("cannot reach the login server");
            if (play::valid(back)) play::close_socket(back);
            return;
        }
        std::atomic<bool> stopped{false};
        auto stop = [&] {
            if (!stopped.exchange(true)) {
                shutdown(client_, SD_BOTH);
                shutdown(back, SD_BOTH);
            }
        };
        std::thread down([&] {
            plain_to_client(back);
            stop();
        });
        client_to_plain(back);
        stop();
        down.join();
        play::close_socket(back);
    }

private:
    bool receive_more() {
        char chunk[16384];
        const int n = recv(client_, chunk, sizeof chunk, 0);
        if (n <= 0) return false;
        incoming_.append(chunk, static_cast<size_t>(n));
        return true;
    }

    bool handshake() {
        const ULONG wanted = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY |
                             ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM;
        bool first = true;
        for (;;) {
            if (incoming_.empty() || need_more_) {
                if (!receive_more()) {
                    // The readiness check connects and closes without a word.
                    if (!first || !incoming_.empty()) log("TLS handshake failed: the client closed the connection");
                    return false;
                }
                need_more_ = false;
            }
            SecBuffer in[2]{{static_cast<ULONG>(incoming_.size()), SECBUFFER_TOKEN, incoming_.data()},
                            {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc in_desc{SECBUFFER_VERSION, 2, in};
            SecBuffer out[1]{{0, SECBUFFER_TOKEN, nullptr}};
            SecBufferDesc out_desc{SECBUFFER_VERSION, 1, out};
            ULONG attributes = 0;
            const auto status = AcceptSecurityContext(&credentials_.handle, first ? nullptr : &context_, &in_desc,
                                                      wanted, 0, first ? &context_ : nullptr, &out_desc, &attributes,
                                                      nullptr);
            if (first && (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED || out[0].cbBuffer)) {
                first = false;
                has_context_ = true;
            }
            if (out[0].pvBuffer && out[0].cbBuffer) {
                const bool sent = send_all(client_, static_cast<const char*>(out[0].pvBuffer), out[0].cbBuffer);
                FreeContextBuffer(out[0].pvBuffer);
                if (!sent) return false;
            }
            if (status == SEC_E_INCOMPLETE_MESSAGE) {
                need_more_ = true;
                continue;
            }
            if (status != SEC_E_OK && status != SEC_I_CONTINUE_NEEDED) {
                log(std::string("TLS handshake failed: ") + Error("the handshake was refused", status).what());
                return false;
            }
            if (in[1].BufferType == SECBUFFER_EXTRA && in[1].cbBuffer)
                incoming_.erase(0, incoming_.size() - in[1].cbBuffer);
            else
                incoming_.clear();
            if (status == SEC_E_OK) break;
            need_more_ = incoming_.empty();
        }
        if (QueryContextAttributesW(&context_, SECPKG_ATTR_STREAM_SIZES, &sizes_) != SEC_E_OK) return false;
        return true;
    }

    void client_to_plain(Socket back) {
        for (;;) {
            if (incoming_.empty() && !receive_more()) return;
            SecBuffer buffers[4]{{static_cast<ULONG>(incoming_.size()), SECBUFFER_DATA, incoming_.data()},
                                 {0, SECBUFFER_EMPTY, nullptr},
                                 {0, SECBUFFER_EMPTY, nullptr},
                                 {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc desc{SECBUFFER_VERSION, 4, buffers};
            const auto status = DecryptMessage(&context_, &desc, 0, nullptr);
            if (status == SEC_E_INCOMPLETE_MESSAGE) {
                if (!receive_more()) return;
                continue;
            }
            if (status == SEC_I_CONTEXT_EXPIRED) return;  // The client said goodbye.
            if (status != SEC_E_OK) {
                log(std::string("closing: ") + Error("cannot decrypt", status).what());
                return;
            }
            std::string plain, extra;
            for (const auto& buffer : buffers) {
                if (buffer.BufferType == SECBUFFER_DATA && buffer.cbBuffer)
                    plain.append(static_cast<const char*>(buffer.pvBuffer), buffer.cbBuffer);
                if (buffer.BufferType == SECBUFFER_EXTRA && buffer.cbBuffer)
                    extra.assign(static_cast<const char*>(buffer.pvBuffer), buffer.cbBuffer);
            }
            incoming_ = extra;
            if (!plain.empty() && !send_all(back, plain.data(), plain.size())) return;
        }
    }

    void plain_to_client(Socket back) {
        std::vector<char> message(sizes_.cbHeader + sizes_.cbMaximumMessage + sizes_.cbTrailer);
        for (;;) {
            const int n = recv(back, message.data() + sizes_.cbHeader, static_cast<int>(sizes_.cbMaximumMessage), 0);
            if (n <= 0) return;
            SecBuffer buffers[4]{{sizes_.cbHeader, SECBUFFER_STREAM_HEADER, message.data()},
                                 {static_cast<ULONG>(n), SECBUFFER_DATA, message.data() + sizes_.cbHeader},
                                 {sizes_.cbTrailer, SECBUFFER_STREAM_TRAILER, message.data() + sizes_.cbHeader + n},
                                 {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc desc{SECBUFFER_VERSION, 4, buffers};
            const auto status = EncryptMessage(&context_, 0, &desc, 0);
            if (status != SEC_E_OK) {
                log(std::string("closing: ") + Error("cannot encrypt", status).what());
                return;
            }
            if (!send_all(client_, message.data(), buffers[0].cbBuffer + buffers[1].cbBuffer + buffers[2].cbBuffer))
                return;
        }
    }

    Socket client_;
    Credentials& credentials_;
    uint16_t forward_;
    CtxtHandle context_{};
    bool has_context_ = false, need_more_ = false;
    std::string incoming_;
    SecPkgContext_StreamSizes sizes_{};
};

inline int run(const Options& options) {
    play::Network network;
    PCCERT_CONTEXT cert = certificate(options.certdir);
    Credentials credentials(cert);
    const Socket listener = socket(AF_INET, SOCK_STREAM, 0);
    const auto address = play::loopback(options.listen, options.host);
    if (!play::valid(listener) || bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 ||
        listen(listener, 16) != 0)
        throw Error("cannot listen on the TLS port");
    log("TLS on " + sanctuary::address::format_ipv4(options.host) + ":" + std::to_string(options.listen) + " -> 127.0.0.1:" + std::to_string(options.forward));
    for (;;) {
        const Socket client = accept(listener, nullptr, nullptr);
        if (!play::valid(client)) continue;
        std::thread([client, &credentials, &options] {
            Connection connection(client, credentials, options.forward);
            connection.run();
        }).detach();
    }
}

}  // namespace sanctuary::tls
#endif
