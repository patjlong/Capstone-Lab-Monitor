#include "net_sync.h"
#include "http_framing.h"
#include "telemetry_json.h"

#include <Arduino.h>
#include <WiFi.h>
#include <errno.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <lwip/dns.h>
#include <lwip/ip_addr.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

namespace llm {

struct WorkerStorage {
    FetchRequest staging_req;
    FetchRequest pending_req;
    FetchRequest active_req;
    FetchResult active_res;
    FetchResult completed_res;
    char host[MAX_ENDPOINT_HOST_BYTES] = {0};
    char path[MAX_ENDPOINT_PATH_BYTES] = {0};
    char http_tx_buf[1024] = {0};
    char body_buf[MAX_PAYLOAD_BYTES + 2] = {0};
    WorkerStackDiag diag_report;
    char diag_http_buf[MAX_PAYLOAD_BYTES + 256] = {0};
};

namespace {

constexpr size_t MAX_DNS_SLOTS = 8;

struct DnsSlot {
    bool in_use = false;
    bool done = false;
    bool ok = false;
    ip_addr_t addr{};
    char host[MAX_ENDPOINT_HOST_BYTES] = {0};
};

DnsSlot g_dns_slots[MAX_DNS_SLOTS];
portMUX_TYPE g_dns_mux = portMUX_INITIALIZER_UNLOCKED;

void dns_found_cb(const char* name, const ip_addr_t* ipaddr, void* arg) {
    (void)name;
    DnsSlot* slot = static_cast<DnsSlot*>(arg);
    if (!slot) return;
    portENTER_CRITICAL(&g_dns_mux);
    if (ipaddr && IP_IS_V4(ipaddr) && ip_2_ip4(ipaddr)->addr != 0) {
        slot->addr = *ipaddr;
        slot->ok = true;
    } else {
        slot->ok = false;
    }
    slot->done = true;
    slot->in_use = false;
    portEXIT_CRITICAL(&g_dns_mux);
}

void dns_start_on_tcpip(void* arg) {
    DnsSlot* slot = static_cast<DnsSlot*>(arg);
    if (!slot) return;
    ip_addr_t out{};
    err_t err = dns_gethostbyname_addrtype(slot->host, &out, &dns_found_cb, slot, LWIP_DNS_ADDRTYPE_IPV4);
    if (err == ERR_OK) {
        portENTER_CRITICAL(&g_dns_mux);
        if (IP_IS_V4(&out) && ip_2_ip4(&out)->addr != 0) {
            slot->addr = out;
            slot->ok = true;
        } else {
            slot->ok = false;
        }
        slot->done = true;
        slot->in_use = false;
        portEXIT_CRITICAL(&g_dns_mux);
    } else if (err != ERR_INPROGRESS) {
        portENTER_CRITICAL(&g_dns_mux);
        slot->ok = false;
        slot->done = true;
        slot->in_use = false;
        portEXIT_CRITICAL(&g_dns_mux);
    }
}

DnsSlot* acquire_dns_slot(const char* host) {
    if (!host || host[0] == '\0' || strlen(host) >= MAX_ENDPOINT_HOST_BYTES) return nullptr;
    DnsSlot* chosen = nullptr;
    portENTER_CRITICAL(&g_dns_mux);
    for (size_t i = 0; i < MAX_DNS_SLOTS; ++i) {
        if (!g_dns_slots[i].in_use) {
            g_dns_slots[i].in_use = true;
            g_dns_slots[i].done = false;
            g_dns_slots[i].ok = false;
            memset(&g_dns_slots[i].addr, 0, sizeof(g_dns_slots[i].addr));
            snprintf(g_dns_slots[i].host, sizeof(g_dns_slots[i].host), "%s", host);
            chosen = &g_dns_slots[i];
            break;
        }
    }
    portEXIT_CRITICAL(&g_dns_mux);
    return chosen;
}

int lwip_bio_send(void* ctx, const unsigned char* buf, size_t len) {
    int fd = *static_cast<const int*>(ctx);
    if (fd < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    int ret = lwip_send(fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return ret;
}

int lwip_bio_recv(void* ctx, unsigned char* buf, size_t len) {
    int fd = *static_cast<const int*>(ctx);
    if (fd < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    int ret = lwip_recv(fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    if (ret == 0) {
        return 0;
    }
    return ret;
}

bool verify_peer_sha256_crt(const mbedtls_x509_crt* peer, const char* expected_hex) {
    if (!peer || !peer->raw.p || peer->raw.len == 0 || !expected_hex) return false;

    uint8_t digest[32];
    if (mbedtls_sha256_ret(peer->raw.p, peer->raw.len, digest, 0) != 0) return false;

    char actual_hex[65];
    for (int i = 0; i < 32; ++i) {
        snprintf(actual_hex + (i * 2), 3, "%02x", digest[i]);
    }
    actual_hex[64] = '\0';

    int diff = 0;
    for (int i = 0; i < 64; ++i) {
        char a = actual_hex[i];
        char b = expected_hex[i];
        if (b >= 'A' && b <= 'F') b = static_cast<char>(b - 'A' + 'a');
        diff |= (a ^ b);
    }
    return diff == 0;
}

void wait_socket_slice(int sock, bool wait_read, bool wait_write, uint32_t ms) {
    if (sock < 0) {
        vTaskDelay(pdMS_TO_TICKS(ms > 0 ? ms : 1));
        return;
    }
    uint32_t wait_ms = (ms > NET_POLL_SLICE_MS) ? NET_POLL_SLICE_MS : ms;
    if (wait_ms == 0) wait_ms = 1;
    fd_set rset;
    fd_set wset;
    fd_set eset;
    FD_ZERO(&rset);
    FD_ZERO(&wset);
    FD_ZERO(&eset);
    if (wait_read) FD_SET(sock, &rset);
    if (wait_write) FD_SET(sock, &wset);
    FD_SET(sock, &eset);
    struct timeval tv;
    tv.tv_sec = static_cast<long>(wait_ms / 1000UL);
    tv.tv_usec = static_cast<long>((wait_ms % 1000UL) * 1000UL);
    select(sock + 1, wait_read ? &rset : nullptr, wait_write ? &wset : nullptr, &eset, &tv);
}

struct EspTlsContext {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context entropy;
    mbedtls_x509_crt ca_cert;
    bool ca_inited = false;
    uint8_t rx_buf[256] = {0};
    size_t rx_pos = 0;
    size_t rx_len = 0;

    EspTlsContext() {
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&conf);
        mbedtls_ctr_drbg_init(&drbg);
        mbedtls_entropy_init(&entropy);
        mbedtls_x509_crt_init(&ca_cert);
    }

    ~EspTlsContext() {
        if (ca_inited) {
            mbedtls_x509_crt_free(&ca_cert);
        }
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&conf);
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&entropy);
        secure_zero(rx_buf, sizeof(rx_buf));
    }
};

class EspAsyncFetchTransport;

class EspTlsByteStream : public ByteStream {
public:
    explicit EspTlsByteStream(EspAsyncFetchTransport& owner) : owner_(owner) {}

    bool connected() override;
    int available() override;
    int read_byte() override;
    int read_bytes(uint8_t* dst, size_t max_len) override;
    uint32_t now_ms() override { return millis(); }
    void sleep_ms(uint32_t ms) override;
    bool aborted() override;

private:
    EspAsyncFetchTransport& owner_;
    bool closed_ = false;
    bool want_write_ = false;
    void pump_rx();
};

class EspAsyncFetchTransport : public AsyncFetchTransport {
public:
    using CancelCheckFn = bool (*)(void* ctx, uint32_t seq);

    EspAsyncFetchTransport(CancelCheckFn cancel_fn, void* cancel_ctx, uint32_t seq)
        : cancel_fn_(cancel_fn), cancel_ctx_(cancel_ctx), seq_(seq), stream_(*this) {}

    ~EspAsyncFetchTransport() override {
        cleanup();
    }

    uint32_t now_ms() override { return millis(); }

    void sleep_ms(uint32_t ms) override {
        if (sock_ >= 0 && (wait_read_ || wait_write_)) {
            wait_socket_slice(sock_, wait_read_, wait_write_, ms);
        } else {
            vTaskDelay(pdMS_TO_TICKS(ms > 0 ? ms : 1));
        }
    }

    bool is_cancelled() override {
        return cancel_fn_ ? cancel_fn_(cancel_ctx_, seq_) : false;
    }

    StepStatus step_dns(const char* host, char* err, size_t err_len) override {
        if (!dns_started_) {
            dns_started_ = true;
            ip4_addr_t v4{};
            if (ip4addr_aton(host, &v4) && v4.addr != 0) {
                IP_SET_TYPE_VAL(resolved_ip_, IPADDR_TYPE_V4);
                *ip_2_ip4(&resolved_ip_) = v4;
                return StepStatus::DONE;
            }
            dns_slot_ = acquire_dns_slot(host);
            if (!dns_slot_) {
                snprintf(err, err_len, "DNS resolver busy (too many pending lookups)");
                return StepStatus::FAILED;
            }
            if (tcpip_callback(&dns_start_on_tcpip, dns_slot_) != ERR_OK) {
                portENTER_CRITICAL(&g_dns_mux);
                dns_slot_->in_use = false;
                dns_slot_->done = true;
                dns_slot_->ok = false;
                portEXIT_CRITICAL(&g_dns_mux);
                dns_slot_ = nullptr;
                snprintf(err, err_len, "DNS dispatch failed");
                return StepStatus::FAILED;
            }
            wait_read_ = false;
            wait_write_ = false;
            return StepStatus::IN_PROGRESS;
        }

        if (!dns_slot_) {
            snprintf(err, err_len, "DNS state missing");
            return StepStatus::FAILED;
        }

        bool done = false;
        bool ok = false;
        ip_addr_t addr{};
        portENTER_CRITICAL(&g_dns_mux);
        done = dns_slot_->done;
        ok = dns_slot_->ok;
        if (done && ok) {
            addr = dns_slot_->addr;
        }
        portEXIT_CRITICAL(&g_dns_mux);

        if (!done) {
            return StepStatus::IN_PROGRESS;
        }
        dns_slot_ = nullptr;
        if (!ok) {
            snprintf(err, err_len, "DNS lookup failed");
            return StepStatus::FAILED;
        }
        resolved_ip_ = addr;
        return StepStatus::DONE;
    }

    StepStatus step_tcp(uint16_t port, char* err, size_t err_len) override {
        if (sock_ < 0) {
            sock_ = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (sock_ < 0) {
                snprintf(err, err_len, "Socket create failed");
                return StepStatus::FAILED;
            }
            int flags = fcntl(sock_, F_GETFL, 0);
            if (flags < 0 || fcntl(sock_, F_SETFL, flags | O_NONBLOCK) < 0) {
                snprintf(err, err_len, "Socket nonblock failed");
                cleanup_socket();
                return StepStatus::FAILED;
            }
            int enable = 1;
            lwip_setsockopt(sock_, IPPROTO_TCP, TCP_NODELAY, &enable, sizeof(enable));

            struct sockaddr_in serv_addr{};
            serv_addr.sin_family = AF_INET;
            serv_addr.sin_addr.s_addr = ip_2_ip4(&resolved_ip_)->addr;
            serv_addr.sin_port = htons(port);

            int rc = lwip_connect(sock_, reinterpret_cast<struct sockaddr*>(&serv_addr), sizeof(serv_addr));
            if (rc == 0) {
                wait_read_ = false;
                wait_write_ = false;
                return StepStatus::DONE;
            }
            if (errno != EINPROGRESS) {
                snprintf(err, err_len, "TCP connect failed (errno %d)", errno);
                cleanup_socket();
                return StepStatus::FAILED;
            }
            wait_read_ = false;
            wait_write_ = true;
            return StepStatus::IN_PROGRESS;
        }

        fd_set wset;
        fd_set eset;
        FD_ZERO(&wset);
        FD_ZERO(&eset);
        FD_SET(sock_, &wset);
        FD_SET(sock_, &eset);
        struct timeval tv{0, 0};
        int sel = select(sock_ + 1, nullptr, &wset, &eset, &tv);
        if (sel < 0) {
            snprintf(err, err_len, "TCP select error");
            cleanup_socket();
            return StepStatus::FAILED;
        }
        if (sel == 0) {
            wait_read_ = false;
            wait_write_ = true;
            return StepStatus::IN_PROGRESS;
        }
        int sockerr = 0;
        socklen_t len = sizeof(sockerr);
        if (getsockopt(sock_, SOL_SOCKET, SO_ERROR, &sockerr, &len) < 0 || sockerr != 0) {
            snprintf(err, err_len, "TCP connect failed (err %d)", sockerr);
            cleanup_socket();
            return StepStatus::FAILED;
        }
        wait_read_ = false;
        wait_write_ = false;
        return StepStatus::DONE;
    }

    StepStatus step_tls_handshake(const FetchRequest& req, const char* host, char* err, size_t err_len) override {
        if (!tls_) {
            tls_ = new (std::nothrow) EspTlsContext();
            if (!tls_) {
                snprintf(err, err_len, "Out of memory for TLS context");
                return StepStatus::FAILED;
            }
            static const char* pers = "llm_esp_tls";
            int rc = mbedtls_ctr_drbg_seed(
                &tls_->drbg, mbedtls_entropy_func, &tls_->entropy,
                reinterpret_cast<const unsigned char*>(pers), strlen(pers));
            if (rc != 0) {
                snprintf(err, err_len, "TLS RNG seed failed (%d)", rc);
                return StepStatus::FAILED;
            }
            rc = mbedtls_ssl_config_defaults(
                &tls_->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
            if (rc != 0) {
                snprintf(err, err_len, "TLS config failed (%d)", rc);
                return StepStatus::FAILED;
            }
            if (req.use_ca) {
                rc = mbedtls_x509_crt_parse(
                    &tls_->ca_cert,
                    reinterpret_cast<const unsigned char*>(req.ca_pem),
                    strlen(req.ca_pem) + 1);
                if (rc != 0) {
                    snprintf(err, err_len, "CA PEM parse failed (%d)", rc);
                    return StepStatus::FAILED;
                }
                tls_->ca_inited = true;
                mbedtls_ssl_conf_authmode(&tls_->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
                mbedtls_ssl_conf_ca_chain(&tls_->conf, &tls_->ca_cert, nullptr);
            } else {
                mbedtls_ssl_conf_authmode(&tls_->conf, MBEDTLS_SSL_VERIFY_NONE);
            }

            mbedtls_ssl_conf_rng(&tls_->conf, mbedtls_ctr_drbg_random, &tls_->drbg);
            rc = mbedtls_ssl_set_hostname(&tls_->ssl, host);
            if (rc != 0) {
                snprintf(err, err_len, "TLS hostname failed (%d)", rc);
                return StepStatus::FAILED;
            }
            rc = mbedtls_ssl_setup(&tls_->ssl, &tls_->conf);
            if (rc != 0) {
                snprintf(err, err_len, "TLS setup failed (%d)", rc);
                return StepStatus::FAILED;
            }
            mbedtls_ssl_set_bio(&tls_->ssl, &sock_, lwip_bio_send, lwip_bio_recv, nullptr);
        }

        int ret = mbedtls_ssl_handshake(&tls_->ssl);
        if (ret == 0) {
            wait_read_ = false;
            wait_write_ = false;
            return StepStatus::DONE;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
            wait_read_ = true;
            wait_write_ = false;
            return StepStatus::IN_PROGRESS;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            wait_read_ = false;
            wait_write_ = true;
            return StepStatus::IN_PROGRESS;
        }
        snprintf(err, err_len, "TLS handshake failed (%d)", ret);
        return StepStatus::FAILED;
    }

    bool verify_tls(const FetchRequest& req, char* err, size_t err_len) override {
        if (!tls_) {
            snprintf(err, err_len, "TLS context missing");
            return false;
        }
        if (req.use_ca) {
            uint32_t flags = mbedtls_ssl_get_verify_result(&tls_->ssl);
            if (flags != 0) {
                snprintf(err, err_len, "TLS CA verification failed (0x%lx)", static_cast<unsigned long>(flags));
                return false;
            }
        }
        if (req.use_pin) {
            const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&tls_->ssl);
            if (!verify_peer_sha256_crt(peer, req.cert_sha256)) {
                snprintf(err, err_len, "TLS peer cert SHA-256 mismatch");
                return false;
            }
        }
        return true;
    }

    StepStatus step_write(const char* data, size_t len, size_t& sent_offset, char* err, size_t err_len) override {
        if (!tls_ || sock_ < 0) {
            snprintf(err, err_len, "TLS socket closed before write");
            return StepStatus::FAILED;
        }
        if (sent_offset >= len) {
            return StepStatus::DONE;
        }
        int ret = mbedtls_ssl_write(
            &tls_->ssl,
            reinterpret_cast<const unsigned char*>(data + sent_offset),
            len - sent_offset);
        if (ret > 0) {
            sent_offset += static_cast<size_t>(ret);
            wait_read_ = false;
            wait_write_ = false;
            return (sent_offset >= len) ? StepStatus::DONE : StepStatus::IN_PROGRESS;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
            wait_read_ = true;
            wait_write_ = false;
            return StepStatus::IN_PROGRESS;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            wait_read_ = false;
            wait_write_ = true;
            return StepStatus::IN_PROGRESS;
        }
        snprintf(err, err_len, "TLS write failed (%d)", ret);
        return StepStatus::FAILED;
    }

    ByteStream& response_stream() override { return stream_; }

    void cleanup() override {
        delete tls_;
        tls_ = nullptr;
        cleanup_socket();
        // Detach without clearing dns_slot_->in_use; lwIP callback owns freeing the slot.
        dns_slot_ = nullptr;
        wait_read_ = false;
        wait_write_ = false;
    }

    EspTlsContext* tls() const { return tls_; }
    int sock() const { return sock_; }

private:
    CancelCheckFn cancel_fn_ = nullptr;
    void* cancel_ctx_ = nullptr;
    uint32_t seq_ = 0;

    bool dns_started_ = false;
    DnsSlot* dns_slot_ = nullptr;
    ip_addr_t resolved_ip_{};
    int sock_ = -1;
    EspTlsContext* tls_ = nullptr;
    bool wait_read_ = false;
    bool wait_write_ = false;
    EspTlsByteStream stream_;

    void cleanup_socket() {
        if (sock_ >= 0) {
            lwip_close(sock_);
            sock_ = -1;
        }
    }
};

void EspTlsByteStream::pump_rx() {
    if (closed_) return;
    EspTlsContext* tls = owner_.tls();
    if (!tls || owner_.sock() < 0) {
        closed_ = true;
        return;
    }
    if (tls->rx_pos < tls->rx_len) {
        return;
    }
    int ret = mbedtls_ssl_read(&tls->ssl, tls->rx_buf, sizeof(tls->rx_buf));
    if (ret > 0) {
        tls->rx_pos = 0;
        tls->rx_len = static_cast<size_t>(ret);
        want_write_ = false;
    } else if (ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
        closed_ = true;
    } else if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
        want_write_ = false;
    } else if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        want_write_ = true;
    } else {
        closed_ = true;
    }
}

bool EspTlsByteStream::connected() {
    EspTlsContext* tls = owner_.tls();
    if (tls && tls->rx_pos < tls->rx_len) return true;
    return !closed_ && tls != nullptr && owner_.sock() >= 0;
}

int EspTlsByteStream::available() {
    EspTlsContext* tls = owner_.tls();
    if (!tls) return 0;
    if (tls->rx_pos < tls->rx_len) {
        return static_cast<int>(tls->rx_len - tls->rx_pos);
    }
    pump_rx();
    return static_cast<int>(tls->rx_len - tls->rx_pos);
}

int EspTlsByteStream::read_byte() {
    if (available() <= 0) return -1;
    EspTlsContext* tls = owner_.tls();
    return static_cast<unsigned char>(tls->rx_buf[tls->rx_pos++]);
}

int EspTlsByteStream::read_bytes(uint8_t* dst, size_t max_len) {
    if (!dst || max_len == 0) return 0;
    int avail = available();
    if (avail <= 0) return 0;
    EspTlsContext* tls = owner_.tls();
    size_t n = static_cast<size_t>(avail);
    if (n > max_len) n = max_len;
    memcpy(dst, tls->rx_buf + tls->rx_pos, n);
    tls->rx_pos += n;
    return static_cast<int>(n);
}

void EspTlsByteStream::sleep_ms(uint32_t ms) {
    wait_socket_slice(owner_.sock(), !want_write_, want_write_, ms);
}

bool EspTlsByteStream::aborted() {
    return owner_.is_cancelled();
}

}  // namespace

void NetSync::begin() {
    WiFi.persistent(false);  // Critical: never persist plaintext Wi-Fi PSK into nvs.net80211
    WiFi.mode(WIFI_OFF);
    connected_profile_ = -1;
    connecting_ = false;
    sntp_configured_ = false;
    in_flight_ = false;
    result_ready_ = false;
    pending_fetch_ = false;
    pending_diag_ = false;
    cancel_all_ = false;
    latest_valid_seq_ = 0;

    if (!storage_) {
        storage_ = new (std::nothrow) WorkerStorage();
    }
    if (!mutex_) {
        mutex_ = xSemaphoreCreateMutex();
    }
    if (!wake_sem_) {
        wake_sem_ = xSemaphoreCreateBinary();
    }
    if (!diag_sem_) {
        diag_sem_ = xSemaphoreCreateBinary();
    }
    if (!worker_task_ && storage_ && mutex_ && wake_sem_ && diag_sem_) {
        xTaskCreatePinnedToCore(
            NetSync::worker_entry,
            "llm_net_fetch",
            NET_WORKER_STACK_BYTES,
            this,
            1,
            reinterpret_cast<TaskHandle_t*>(&worker_task_),
            0);
    }
}

void NetSync::disconnect() {
    cancel_all_ = true;
    WiFi.disconnect(true, true);
    WiFi.mode(WIFI_OFF);
    connected_profile_ = -1;
    connecting_ = false;
}

void NetSync::cancel_stale(uint32_t active_gen) {
    if (active_gen > latest_valid_seq_) {
        latest_valid_seq_ = active_gen;
    }
}

bool NetSync::is_req_cancelled(uint32_t seq) const {
    return cancel_all_ || (seq < latest_valid_seq_);
}

bool NetSync::is_wifi_connected() const {
    return WiFi.status() == WL_CONNECTED;
}

int NetSync::wifi_rssi() const {
    return is_wifi_connected() ? WiFi.RSSI() : 0;
}

void NetSync::local_ip_str(char* out, size_t out_sz) const {
    if (!out || out_sz == 0) return;
    if (!is_wifi_connected()) {
        snprintf(out, out_sz, "0.0.0.0");
        return;
    }
    IPAddress ip = WiFi.localIP();
    snprintf(out, out_sz, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

bool NetSync::ensure_wifi(const RoomProfileMeta& profile, CredVault& vault, MonitorRuntime& rt, uint32_t now_ms) {
    if (profile.auth_mode != AUTH_SHARED_PSK) {
        rt.last_wifi_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error),
                 "Enterprise 802.1X unsupported without EAP certs; use shared-password profile");
        return false;
    }
    if (vault.has_pin() && !vault.is_unlocked()) {
        rt.last_wifi_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error), "Vault locked; run 'vault unlock <passphrase>'");
        return false;
    }
    const bool has_usable_psk = profile.has_psk || profile.ram_psk;
    if (profile.ssid[0] == '\0' || !has_usable_psk) {
        rt.last_wifi_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error), "Profile %u missing SSID or shared PSK", profile.id);
        return false;
    }

    if (is_wifi_connected() && connected_profile_ == static_cast<int8_t>(profile.id)) {
        rt.last_wifi_error = false;
        connecting_ = false;
        if (!sntp_configured_) {
            configTime(0, 0, "pool.ntp.org", "time.nist.gov");
            sntp_configured_ = true;
        }
        if (!rt.clock_trusted || (now_ms - rt.device_epoch_sync_ms) >= 60000UL) {
            time_t now_epoch = time(nullptr);
            if (now_epoch > 1700000000) {
                set_trusted_wall_clock(rt, static_cast<uint64_t>(now_epoch), now_ms);
            }
        }
        return true;
    }

    if (!connecting_ || connected_profile_ != static_cast<int8_t>(profile.id)) {
        char psk[128] = {0};
        if (!vault.load_secret(profile.id, "psk", psk, sizeof(psk))) {
            secure_zero(psk, sizeof(psk));
            rt.last_wifi_error = true;
            snprintf(rt.last_error, sizeof(rt.last_error), "Failed to load PSK from vault/RAM");
            return false;
        }
        WiFi.persistent(false);
        WiFi.mode(WIFI_STA);
        WiFi.disconnect(false, true);
        WiFi.begin(profile.ssid, psk);
        secure_zero(psk, sizeof(psk));
        connected_profile_ = static_cast<int8_t>(profile.id);
        connect_started_ms_ = now_ms;
        connecting_ = true;
        rt.last_wifi_error = false;
        return false;
    }

    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) {
        connecting_ = false;
        rt.last_wifi_error = false;
        if (!sntp_configured_) {
            configTime(0, 0, "pool.ntp.org", "time.nist.gov");
            sntp_configured_ = true;
        }
        return true;
    }
    if (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL || (now_ms - connect_started_ms_) > 15000UL) {
        connecting_ = false;
        rt.last_wifi_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error),
                 st == WL_NO_SSID_AVAIL ? "SSID not found" : "Wi-Fi connect timeout/auth fail");
        return false;
    }
    return false;
}

bool NetSync::is_fetch_in_flight() const {
    return in_flight_;
}

bool NetSync::start_fetch(uint32_t request_seq, const RoomProfileMeta& profile, CredVault& vault, MonitorRuntime& rt, uint32_t now_ms) {
    if (!storage_ || !worker_task_) {
        rt.last_http_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error), "Network worker unavailable (OOM)");
        return false;
    }
    if (in_flight_) {
        return false;
    }
    rt.last_sync_attempt_ms = now_ms;
    rt.last_tls_error = false;
    rt.last_http_error = false;

    char url_err[96] = {0};
    if (!validate_https_endpoint(profile.endpoint_url, url_err, sizeof(url_err))) {
        rt.last_http_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error), "Invalid URL: %.80s", url_err);
        return false;
    }

    bool use_ca = profile.has_ca_pem;
    bool use_pin = validate_sha256_hex(profile.cert_sha256);
    if (!use_ca && !use_pin) {
        rt.last_tls_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error),
                 "TLS trust anchor missing (set CA PEM or SHA-256 pin)");
        return false;
    }

    SemaphoreHandle_t mtx = reinterpret_cast<SemaphoreHandle_t>(mutex_);
    SemaphoreHandle_t sem = reinterpret_cast<SemaphoreHandle_t>(wake_sem_);
    if (!mtx || !sem) {
        return false;
    }

    xSemaphoreTake(mtx, portMAX_DELAY);
    if (in_flight_ || pending_diag_) {
        xSemaphoreGive(mtx);
        return false;
    }

    FetchRequest& req = storage_->staging_req;
    req = FetchRequest{};
    req.request_seq = request_seq;
    req.profile_id = profile.id;
    int url_n = snprintf(req.endpoint_url, sizeof(req.endpoint_url), "%s", profile.endpoint_url);
    if (url_n <= 0 || static_cast<size_t>(url_n) >= sizeof(req.endpoint_url)) {
        secure_zero(&req, sizeof(req));
        xSemaphoreGive(mtx);
        rt.last_http_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error), "Endpoint URL truncated");
        return false;
    }
    snprintf(req.cert_sha256, sizeof(req.cert_sha256), "%s", profile.cert_sha256);
    req.use_ca = use_ca;
    req.use_pin = use_pin;

    if (use_ca && (!vault.load_ca_pem(profile.id, req.ca_pem, sizeof(req.ca_pem)) || req.ca_pem[0] == '\0')) {
        secure_zero(&req, sizeof(req));
        xSemaphoreGive(mtx);
        rt.last_tls_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error), "Failed to load CA PEM from NVS");
        return false;
    }

    if (profile.has_token || profile.ram_token) {
        if (vault.has_pin() && !vault.is_unlocked()) {
            secure_zero(&req, sizeof(req));
            xSemaphoreGive(mtx);
            rt.last_http_error = true;
            snprintf(rt.last_error, sizeof(rt.last_error), "Vault locked; cannot load API token");
            return false;
        }
        req.has_token = vault.load_secret(profile.id, "tok", req.token, sizeof(req.token));
        if (!req.has_token) {
            secure_zero(&req, sizeof(req));
            xSemaphoreGive(mtx);
            rt.last_http_error = true;
            snprintf(rt.last_error, sizeof(rt.last_error), "Failed to load API token");
            return false;
        }
    }

    cancel_all_ = false;
    if (request_seq > latest_valid_seq_) {
        latest_valid_seq_ = request_seq;
    }
    storage_->pending_req = req;
    secure_zero(&req, sizeof(req));
    pending_fetch_ = true;
    result_ready_ = false;
    in_flight_ = true;
    xSemaphoreGive(mtx);

    xSemaphoreGive(sem);
    return true;
}

bool NetSync::take_completed_result(FetchResult& out) {
    SemaphoreHandle_t mtx = reinterpret_cast<SemaphoreHandle_t>(mutex_);
    if (!mtx || !storage_) return false;
    bool got = false;
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (result_ready_) {
        out = storage_->completed_res;
        storage_->completed_res = FetchResult{};
        result_ready_ = false;
        got = true;
    }
    xSemaphoreGive(mtx);
    return got;
}

bool NetSync::run_offline_stack_diag(WorkerStackDiag& out) {
    out = WorkerStackDiag{};
    if (!storage_ || !worker_task_ || !mutex_ || !wake_sem_ || !diag_sem_) {
        snprintf(out.error, sizeof(out.error), "Worker task/storage not initialized");
        return false;
    }
    SemaphoreHandle_t mtx = reinterpret_cast<SemaphoreHandle_t>(mutex_);
    SemaphoreHandle_t wake = reinterpret_cast<SemaphoreHandle_t>(wake_sem_);
    SemaphoreHandle_t done = reinterpret_cast<SemaphoreHandle_t>(diag_sem_);

    xSemaphoreTake(mtx, portMAX_DELAY);
    if (in_flight_ || pending_diag_) {
        xSemaphoreGive(mtx);
        snprintf(out.error, sizeof(out.error), "Worker busy; retry when idle");
        return false;
    }
    // Drain any stale completion token
    xSemaphoreTake(done, 0);
    storage_->diag_report = WorkerStackDiag{};
    pending_diag_ = true;
    xSemaphoreGive(mtx);

    xSemaphoreGive(wake);
    if (xSemaphoreTake(done, pdMS_TO_TICKS(5000)) != pdTRUE) {
        snprintf(out.error, sizeof(out.error), "Worker diagnostic timeout");
        return false;
    }

    xSemaphoreTake(mtx, portMAX_DELAY);
    out = storage_->diag_report;
    xSemaphoreGive(mtx);
    return out.ok;
}

void NetSync::worker_entry(void* arg) {
    NetSync* self = reinterpret_cast<NetSync*>(arg);
    if (self) self->worker_loop();
    vTaskDelete(nullptr);
}

void NetSync::worker_loop() {
    SemaphoreHandle_t mtx = reinterpret_cast<SemaphoreHandle_t>(mutex_);
    SemaphoreHandle_t sem = reinterpret_cast<SemaphoreHandle_t>(wake_sem_);
    for (;;) {
        xSemaphoreTake(sem, portMAX_DELAY);

        bool do_diag = false;
        bool do_fetch = false;
        xSemaphoreTake(mtx, portMAX_DELAY);
        if (pending_diag_) {
            pending_diag_ = false;
            do_diag = true;
        }
        if (pending_fetch_) {
            pending_fetch_ = false;
            storage_->active_req = storage_->pending_req;
            secure_zero(&storage_->pending_req, sizeof(storage_->pending_req));
            do_fetch = true;
        }
        xSemaphoreGive(mtx);

        if (do_diag) {
            execute_diag();
        }
        if (do_fetch) {
            execute_fetch(storage_->active_req, storage_->active_res);
            secure_zero(&storage_->active_req, sizeof(storage_->active_req));

            xSemaphoreTake(mtx, portMAX_DELAY);
            storage_->completed_res = storage_->active_res;
            storage_->active_res = FetchResult{};
            result_ready_ = true;
            in_flight_ = false;
            xSemaphoreGive(mtx);
        }
    }
}

void NetSync::execute_diag() {
    SemaphoreHandle_t mtx = reinterpret_cast<SemaphoreHandle_t>(mutex_);
    SemaphoreHandle_t done = reinterpret_cast<SemaphoreHandle_t>(diag_sem_);

    WorkerStackDiag rep;
    run_worker_parse_diag_on_buffers(
        storage_->diag_http_buf,
        sizeof(storage_->diag_http_buf),
        storage_->body_buf,
        sizeof(storage_->body_buf),
        storage_->active_res,
        rep);
    storage_->active_res = FetchResult{};
    secure_zero(storage_->diag_http_buf, sizeof(storage_->diag_http_buf));
    secure_zero(storage_->body_buf, sizeof(storage_->body_buf));

    const uint32_t hwm = static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr));
    rep.stack_total_bytes = static_cast<uint32_t>(NET_WORKER_STACK_BYTES);
    rep.stack_hwm_bytes = hwm;
    rep.stack_peak_used_bytes = (hwm <= rep.stack_total_bytes) ? (rep.stack_total_bytes - hwm) : 0;
    rep.free_heap_bytes = ESP.getFreeHeap();

    xSemaphoreTake(mtx, portMAX_DELAY);
    storage_->diag_report = rep;
    xSemaphoreGive(mtx);
    xSemaphoreGive(done);
}

void NetSync::execute_fetch(FetchRequest& req, FetchResult& res) {
    struct CancelAdapter {
        static bool check(void* ctx, uint32_t seq) {
            return static_cast<const NetSync*>(ctx)->is_req_cancelled(seq);
        }
    };
    EspAsyncFetchTransport tx(&CancelAdapter::check, this, req.request_seq);
    run_bounded_fetch_lifecycle(
        tx,
        req,
        res,
        storage_->host,
        sizeof(storage_->host),
        storage_->path,
        sizeof(storage_->path),
        storage_->http_tx_buf,
        sizeof(storage_->http_tx_buf),
        storage_->body_buf,
        sizeof(storage_->body_buf));
    secure_zero(storage_->host, sizeof(storage_->host));
    secure_zero(storage_->path, sizeof(storage_->path));
    secure_zero(storage_->http_tx_buf, sizeof(storage_->http_tx_buf));
    secure_zero(storage_->body_buf, sizeof(storage_->body_buf));
}

}  // namespace llm
