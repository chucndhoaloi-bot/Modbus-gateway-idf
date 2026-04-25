# Phase B.1 — HTTPS thay HTTP

> Mục tiêu: hiểu vì sao **bắt buộc** dùng HTTPS cho web UI / API quản trị
> trong môi trường công nghiệp, nắm được TLS hoạt động ra sao, rồi áp dụng
> `esp_https_server` thay cho `esp_http_server` trong component `gw_web`.

---

## 1. Vấn đề thực tế

Hiện tại web UI gateway chạy **HTTP cleartext** trên port 80, có Basic Auth
mặc định `admin/admin`. Đặt gateway trong cabinet nhà máy — kẻ tấn công có
thể là:

* Kỹ thuật viên nhà thầu có laptop nối vào switch cabinet 5 phút.
* Worm chạy trên 1 PC SCADA bị nhiễm, scan subnet 192.168.x.x.
* Thiết bị MITM cắm thẳng vào port mirror của switch (rất dễ với switch
  managed cấp consumer).

Họ chỉ cần **bắt 1 gói tin TCP port 80**:

```
GET /api/config HTTP/1.1
Host: 192.168.1.50
Authorization: Basic YWRtaW46YWRtaW4=     ← base64("admin:admin")
```

Decode 7 ký tự base64 → có ngay tài khoản. Sau đó:

* `POST /api/config` → đổi IP, đổi port, disable auth.
* `POST /api/ota` → flash firmware độc tự build, gateway sẽ chạy code họ
  muốn (mở reverse shell, làm pivot vào OT network).
* Gửi Modbus FC06 độc tới slave PLC qua chính gateway → đổi setpoint,
  ngừng dây chuyền, thậm chí phá thiết bị.

→ **Đây là bài toán confidentiality + authentication on the wire**.
HTTPS giải quyết cả 3 thứ:

| Thuộc tính | HTTP có không? | HTTPS có không? |
|---|---|---|
| Confidentiality (mã hoá nội dung) | ❌ | ✅ |
| Integrity (chống sửa giữa đường) | ❌ | ✅ |
| Server authentication (đúng gateway, không phải fake) | ❌ | ✅ |

---

## 2. Lý thuyết — TLS hoạt động ra sao?

TLS = **Transport Layer Security**, kế thừa SSL.
Phiên bản đang dùng phổ biến: **TLS 1.2** (2008) và **TLS 1.3** (2018).
ESP-IDF v5 dùng mbedTLS, hỗ trợ cả 2.

### 2.1 Sơ đồ tổng thể

```
Client (browser)                              Gateway (ESP32)
   |                                              |
   |  ── 1. ClientHello ─────────────────────────>|
   |     • TLS version supported                  |
   |     • Random (32 B)                          |
   |     • Cipher suites list                     |
   |     • Extensions (SNI, ...)                  |
   |                                              |
   |<─ 2. ServerHello ──────────────────────────  |
   |     • Chosen TLS version                     |
   |     • Random (32 B)                          |
   |     • Chosen cipher suite                    |
   |                                              |
   |<─ 3. Certificate ──────────────────────────  |
   |     X.509 cert chain (server's public key)   |
   |                                              |
   |<─ 4. ServerKeyExchange (ECDHE params) ─────  |
   |<─ 5. ServerHelloDone ──────────────────────  |
   |                                              |
   |  ── 6. ClientKeyExchange ───────────────────>|
   |     ECDHE share của client                   |
   |                                              |
   |  ── 7. ChangeCipherSpec ────────────────────>|
   |  ── 8. Finished (encrypted) ────────────────>|
   |                                              |
   |<─ 9. ChangeCipherSpec ─────────────────────  |
   |<─ 10. Finished (encrypted) ────────────────  |
   |                                              |
   |  ════ Application data (encrypted) ═════════ |
```

Toàn bộ handshake xảy ra ở **port 443**. Sau bước 10, mọi byte đều được
mã hoá bằng symmetric key derived từ ECDHE.

### 2.2 Các khái niệm cần phân biệt

| Khái niệm | Vai trò |
|---|---|
| **Public-key crypto** (RSA, ECDSA) | Server có 1 cặp `(private_key, public_key)`. Public phát đi qua certificate, private giữ tuyệt mật. Dùng để **xác thực server**. |
| **Key exchange** (ECDHE, DHE) | Cách 2 bên cùng tính ra 1 secret chung mà không gửi nó qua đường dây. Bí mật này → derive thành **symmetric key**. |
| **Symmetric crypto** (AES-GCM, ChaCha20) | Mã hoá data thực tế trong session. Nhanh hơn public-key 1000 lần. |
| **HMAC / AEAD** | Đảm bảo integrity — bất kỳ bit nào bị flip ở giữa đường, decryptor sẽ fail. |
| **Certificate** (X.509) | "Hộ chiếu" của server: chứa public key + tên domain + chữ ký của CA. |
| **CA — Certificate Authority** | Bên thứ ba (Let's Encrypt, DigiCert, hoặc internal CA của công ty) ký các certificate. Browser tin vài chục CA gốc. |
| **Self-signed cert** | Server tự ký, không có CA tin cậy. Browser sẽ cảnh báo "Not secure". OK cho mạng internal nếu user import cert vào trust store. |

### 2.3 Cipher suite — tên dài "đáng sợ"

Ví dụ: `TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256`

Phân tích:
```
TLS_                    Giao thức
ECDHE_                  Key exchange: Elliptic-Curve Diffie-Hellman Ephemeral
ECDSA_                  Authentication: ECDSA chữ ký số
WITH_AES_128_GCM_       Symmetric: AES-128 ở mode GCM (AEAD)
SHA256                  Hash dùng cho key derivation
```

TLS 1.3 đơn giản hơn nhiều: chỉ còn 5 suite, đa số dùng AEAD + ECDHE.

### 2.4 ECDSA P-256 vs RSA-2048 cho ESP32

| | RSA-2048 | ECDSA P-256 |
|---|---|---|
| Cường độ ~ tương đương | 112-bit | 128-bit |
| Kích thước public key | 256 B | 64 B |
| Thời gian sign trên ESP32 (mbedTLS) | ~700 ms | ~50 ms |
| Thời gian verify | ~25 ms | ~70 ms |
| Cert + chain phổ biến | 2-4 KB | 0.5-1 KB |

→ **Chọn ECDSA P-256** cho thiết bị nhúng. Handshake nhẹ hơn, RAM ít hơn,
flash ít hơn.

---

## 3. Data structures (trong mbedTLS / ESP-IDF)

### 3.1 X.509 certificate

Certificate thực tế là 1 cấu trúc ASN.1 DER, sau đó encode base64 + bọc bằng
header/footer thành PEM. Khi đọc bằng mbedTLS:

```c
mbedtls_x509_crt cert;        /* dạng cây — 1 cert + parent chain */
mbedtls_x509_crt_init(&cert);
mbedtls_x509_crt_parse(&cert, pem_data, pem_len);
/*
 * cert.raw          — bytes DER gốc
 * cert.subject      — distinguished name "CN=gateway.local, O=..."
 * cert.issuer       — DN của CA
 * cert.pk           — public key (RSA hay ECDSA)
 * cert.valid_from   — thời gian bắt đầu hiệu lực
 * cert.valid_to     — thời gian hết hạn
 * cert.next         — pointer đến cert kế tiếp trong chain (nullable)
 */
```

### 3.2 ESP-IDF wrapper — `httpd_ssl_config_t`

ESP-IDF gói gọn mbedTLS cho dễ dùng:

```c
httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();

cfg.servercert      = server_cert_pem_start;     /* PEM bytes */
cfg.servercert_len  = server_cert_pem_end - server_cert_pem_start;
cfg.prvtkey_pem     = server_key_pem_start;
cfg.prvtkey_len     = server_key_pem_end - server_key_pem_start;
cfg.port_secure     = 443;
cfg.transport_mode  = HTTPD_SSL_TRANSPORT_SECURE;

httpd_handle_t server = NULL;
httpd_ssl_start(&server, &cfg);
```

Bên trong `httpd_ssl_start` nó:
1. Tạo TCP listen socket port 443.
2. Mỗi accept → wrap socket bằng `esp_tls_t` (mbedTLS context).
3. Chạy handshake.
4. Sau khi handshake thành công, dispatch URI handler **giống hệt** httpd thường.

→ **Code handler không thay đổi**. Đây là điểm đẹp của ESP-IDF.

### 3.3 Memory footprint

Một session TLS active chiếm ~20-25 KB heap (mbedTLS workspace + read/write
buffer). Với `max_open_sockets = 4` thì tốn ~100 KB RAM. ESP32 có 320 KB, ổn
nhưng phải tính trong budget.

→ Trong file `gw_web` mới, set `cfg.max_open_sockets = 4` (mặc định 7).

---

## 4. Thuật toán — sinh self-signed cert ECDSA P-256

Bằng `openssl` trên máy Linux:

```bash
# 1. Sinh private key ECDSA curve P-256 (prime256v1)
openssl ecparam -name prime256v1 -genkey -noout -out server.key

# 2. Tạo self-signed cert hiệu lực 10 năm
openssl req -new -x509 -key server.key -out server.crt -days 3650 \
        -subj "/CN=modbus-gw.local/O=Hoa Loi/C=VN" \
        -addext "subjectAltName=DNS:modbus-gw.local,IP:192.168.1.50"

# 3. Kiểm tra
openssl x509 -in server.crt -text -noout | head -30
```

Hai file PEM ra đời. **Embed thẳng vào firmware** (đơn giản nhất, không
cần cấp phát động):

```cmake
EMBED_TXTFILES "certs/server.crt" "certs/server.key"
```

→ ESP-IDF generate symbol:
```c
extern const uint8_t server_cert_pem_start[] asm("_binary_server_crt_start");
extern const uint8_t server_cert_pem_end[]   asm("_binary_server_crt_end");
extern const uint8_t server_key_pem_start[]  asm("_binary_server_key_start");
extern const uint8_t server_key_pem_end[]    asm("_binary_server_key_end");
```

> ⚠️ Giai đoạn học thì OK, nhưng **production** phải sinh cert *runtime*
> trên device theo MAC address (mỗi gateway cert riêng) hoặc dùng CA nội
> bộ. Sẽ bàn ở Phase E (fleet-ops).

---

## 5. Triển khai — diff trên `gw_web` component

### 5.1 Layout component sau Phase B.1

```
components/gw_web/
├── CMakeLists.txt         ← thêm EMBED_TXTFILES
├── gw_web.h
├── gw_web.c               ← chuyển httpd_start → httpd_ssl_start
├── certs/
│   ├── server.crt         ← PEM, ECDSA P-256, valid 10 năm
│   └── server.key         ← private key (CHỈ DEMO — KHÔNG dùng thật)
└── web/
    ├── index.html
    ├── style.css
    └── app.js
```

### 5.2 Diff `gw_web.c` (rút gọn)

**Trước (Phase A):**
```c
httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
cfg.server_port = 80;
httpd_handle_t s = NULL;
httpd_start(&s, &cfg);
```

**Sau (Phase B.1):**
```c
extern const uint8_t srv_crt[] asm("_binary_server_crt_start");
extern const uint8_t srv_crt_end[] asm("_binary_server_crt_end");
extern const uint8_t srv_key[] asm("_binary_server_key_start");
extern const uint8_t srv_key_end[] asm("_binary_server_key_end");

httpd_ssl_config_t cfg  = HTTPD_SSL_CONFIG_DEFAULT();
cfg.servercert          = srv_crt;
cfg.servercert_len      = srv_crt_end - srv_crt;
cfg.prvtkey_pem         = srv_key;
cfg.prvtkey_len         = srv_key_end - srv_key;
cfg.port_secure         = 443;
cfg.max_open_sockets    = 4;            /* RAM budget */
cfg.httpd.max_uri_handlers = 16;
cfg.httpd.stack_size       = 10240;     /* TLS handshake cần stack lớn hơn */

httpd_handle_t s = NULL;
httpd_ssl_start(&s, &cfg);
```

Tất cả URI handler **giữ nguyên** — chỉ đổi `start_webserver()` body.

### 5.3 Diff `CMakeLists.txt`

```cmake
idf_component_register(
    SRCS         "gw_web.c"
    INCLUDE_DIRS "."
    EMBED_FILES     "web/index.html"
                    "web/style.css"
                    "web/app.js"
    EMBED_TXTFILES  "certs/server.crt"
                    "certs/server.key"
    REQUIRES        esp_http_server esp_https_server log
    PRIV_REQUIRES   gw_auth gw_config gw_diag gw_health gw_ota
                    modbus_gateway_core net_eth json esp_timer esp_system
)
```

### 5.4 Optional — redirect HTTP → HTTPS

Để mở browser gõ `http://...` không bị "không vào được", chạy thêm 1 httpd
plain text trên port 80, mọi request → 301 redirect tới `https://...`:

```c
static esp_err_t redirect_handler(httpd_req_t *req)
{
    char host[64];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK)
        strcpy(host, "modbus-gw.local");
    char loc[128];
    snprintf(loc, sizeof(loc), "https://%s%s", host, req->uri);
    httpd_resp_set_status(req, "301 Moved Permanently");
    httpd_resp_set_hdr(req, "Location", loc);
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}
```

---

## 6. Test sau khi flash

```bash
# 1. Browser → bấm "Advanced → Continue" 1 lần (self-signed warning).
firefox https://192.168.1.50/

# 2. Kiểm tra cert từ command line
openssl s_client -connect 192.168.1.50:443 -showcerts </dev/null \
        | openssl x509 -text -noout | head -20

# 3. curl với --cacert pin để chấp nhận self-signed
curl --cacert components/gw_web/certs/server.crt \
     --resolve modbus-gw.local:443:192.168.1.50 \
     https://modbus-gw.local/api/status -u admin:admin

# 4. Wireshark / tcpdump — port 443 phải toàn ApplicationData encrypted,
#    KHÔNG còn thấy "GET /api/..." cleartext.
sudo tcpdump -i eth0 'host 192.168.1.50 and port 443' -A
```

---

## 7. Rủi ro & cảnh báo production

* **Cert PEM commit trong repo** = ai clone repo cũng có private key → có
  thể fake gateway. **Phase E** sẽ tự sinh cert lúc first-boot, lưu vào
  NVS riêng, KHÔNG embed.
* **Đồng hồ ESP32 mặc định = 1970** — TLS sẽ kêu "cert not yet valid". Bắt
  buộc có **NTP sync** trước khi accept handshake. → Sẽ làm ở Phase C.
* **Browser cache** TLS error nếu cert sai SAN — luôn thêm `subjectAltName`
  match đúng IP/hostname device.
* RAM trên ESP32 đủ cho 4 client TLS + 1 RTU worker + lwIP, nhưng nếu Phase
  D thêm MQTT TLS thì phải đo lại — **mbedTLS context = 18 KB/socket**.

---

## 8. Bài tập tự làm (recommended)

1. **Đo handshake time**: thêm `esp_timer_get_time()` trước/sau
   `httpd_ssl_start_session` (qua hook). So sánh ECDSA vs RSA.
2. **Disable TLS 1.0/1.1** trong sdkconfig (`CONFIG_MBEDTLS_SSL_PROTO_TLS1
   _2` enable, others disable). Kiểm tra bằng `nmap --script ssl-enum-ciphers`.
3. **Pin certificate trong app.js**: dùng `Subresource Integrity` hoặc
   trust-on-first-use bằng localStorage. Nếu cert đổi đột ngột → cảnh báo.
4. **Chuyển sang dual-cert**: 1 cert ECDSA + 1 cert RSA fallback cho
   client cũ. (hint: `cfg.servercert_alt`).
5. Vẽ lại diagram TLS 1.3 (chỉ 1 round-trip) — thấy nó đẹp hơn 1.2 thế nào.

---

## 9. Tóm tắt 1 màn hình

| Nội dung | Quyết định |
|---|---|
| Giao thức | TLS 1.2 + 1.3 (mbedTLS mặc định ESP-IDF v5) |
| Public-key | ECDSA P-256 |
| Key exchange | ECDHE |
| Symmetric | AES-128-GCM (AEAD) |
| Cert format | X.509, PEM, self-signed 10y |
| Cert deployment | EMBED_TXTFILES (demo) → runtime gen ở Phase E |
| Library | `esp_https_server` (wrapper mbedTLS) |
| Port | 443 (kèm 80 redirect) |
| RAM cost | ~20 KB / TLS session × 4 = 80 KB |

---

> **Tiếp theo (B.2)**: tại sao OTA cũng phải kèm chữ ký số, không chỉ cần
> HTTPS — sẽ giải thích supply-chain attack, secure boot chain, và bật
> `CONFIG_SECURE_SIGNED_APPS_SCHEME=ECDSA` trong sdkconfig.
