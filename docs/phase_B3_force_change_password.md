# Phase B.3 — Ép đổi mật khẩu lần đầu (force change password)

> Mục tiêu: sau lần boot đầu, gateway **không cho phép** dùng tài khoản
> mặc định `admin/admin`. Người vận hành **bắt buộc** phải đổi password
> trước khi truy cập bất kỳ endpoint quản trị nào.

---

## 1. Vấn đề thực tế

HTTPS (B.1) + Signed OTA (B.2) đã chặn 2 vector lớn. Nhưng còn 1 vấn đề
"con người": 90% sự cố security trong OT/ICS không phải do mã hoá yếu —
mà do **password mặc định không bao giờ được đổi**.

Các vụ điển hình:

* Mirai botnet (2016) — quét port telnet/HTTP, thử ~60 cặp
  `admin/admin`, `root/123456`, `support/support`. Đa số camera, DVR,
  router IoT trúng. Cùng nguyên lý áp dụng cho gateway nhúng.
* Stuxnet — 1 trong nhiều vector là Siemens hardcoded password trong
  WinCC.
* Báo cáo Dragos 2023 — 47% gateway / RTU công nghiệp khảo sát vẫn
  đang chạy với credential mặc định nhà sản xuất.

→ Bài toán: **buộc người dùng phải đổi password trước khi thiết bị có
ích cho bất kỳ ai**.

Cơ chế cổ điển trong các thiết bị router/PLC tốt:

1. NVS có cờ `must_change_password = true` lúc factory default.
2. Bất kỳ API nào (trừ "đổi password" + "status") đều trả `423 Locked`
   tới khi cờ về false.
3. Web UI detect cờ → hiện modal "Set new password" trước khi cho thao
   tác bất cứ thứ gì.
4. Sau khi password mới ≠ default được save → cờ → false.
5. Reset config về factory → cờ về true.

---

## 2. Lý thuyết — secure UX state machine

```
              ┌─────────────────────────────────┐
              │   FRESH BOOT / FACTORY RESET    │
              │   must_change_password = true   │
              └────────────────┬────────────────┘
                               │
                  POST /api/config/password
                   (new ≠ "admin"  &&  len ≥ 8)
                               │
                               ▼
              ┌─────────────────────────────────┐
              │   NORMAL OPERATION              │
              │   must_change_password = false  │
              └─────────────────────────────────┘
```

3 ràng buộc:

* **Endpoint mở khi locked**: chỉ `/api/status` (để biết flag) và
  `/api/config/password` (để thoát locked). Mọi GET/POST khác → 423.
* **Pháp lý mật khẩu mới**:
  - Không bằng `admin`, `password`, `12345678`, ...
  - Độ dài ≥ 8.
  - Không phải username (không cho `auth_user = admin, auth_pass = admin`).
* **Sau reset NVS**: cờ phải về true (factory state). Đó là lý do giá trị
  default = true, không phải false.

---

## 3. Data structure thay đổi

### 3.1 `gw_config_t` (gw_config.h)

Thêm 1 byte:
```c
typedef struct {
    /* ... existing fields ... */
    uint8_t  auth_enabled;
    char     auth_user[32];
    char     auth_pass[32];
    uint8_t  must_change_password;     /* ← Phase B.3, default 1 */
    /* ... */
} gw_config_t;
```

Bump `CONFIG_VERSION` từ 2 → 3, để config cũ trong NVS được migrate
(NVS_open thấy version mismatch sẽ overwrite từ defaults).

### 3.2 NVS migration

```c
/* config_load — tóm tắt */
nvs_get_u8(h, "version", &ver);
if (ver != CONFIG_VERSION) {
    config_set_defaults();             /* sets must_change_password = 1 */
    return config_save();              /* writes version = 3 */
}
```

Người vận hành đã có config v2 sẽ thấy: lần boot đầu sau khi flash phase
B.3 → cờ tự reset về `1`, **dù họ đã đổi password ở phase trước**. Đây
là lựa chọn an toàn (better safe than sorry); document rõ trong
release notes.

### 3.3 Endpoint mới

```c
POST /api/config/password
{
    "new_pass": "S3cur3-G4tew4y"
}
```

Body validate, save NVS, set `must_change_password = 0`, save lại, trả
200. Dùng cùng `gw_auth_check()` — tức người gọi vẫn cần biết password
hiện tại (default `admin/admin` nếu chưa đổi).

---

## 4. Thuật toán chi tiết

### 4.1 Middleware "is locked?"

Một helper duy nhất gọi đầu mỗi handler:

```c
static bool reject_if_locked(httpd_req_t *req)
{
    if (!gw_config.must_change_password) return false;   /* unlocked */

    /* whitelist 2 path */
    if (strcmp(req->uri, "/api/status") == 0)            return false;
    if (strcmp(req->uri, "/api/config/password") == 0)   return false;
    if (strncmp(req->uri, "/", 2) == 0
        && strlen(req->uri) <= 1)                        return false; /* let UI load */
    if (strstr(req->uri, "style.css") || strstr(req->uri, "app.js"))
                                                          return false;

    httpd_resp_set_status(req, "423 Locked");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req,
        "{\"error\":\"must_change_password\",\""
        "msg\":\"Set a new admin password before using the API.\"}");
    return true;
}
```

Mọi handler API thêm 1 dòng đầu:
```c
static esp_err_t h_post_config(httpd_req_t *req)
{
    if (!gw_auth_check(req)) return ESP_OK;
    if (reject_if_locked(req)) return ESP_OK;
    /* ...existing logic... */
}
```

### 4.2 Validate password mới

```c
static const char *weak_passwords[] = {
    "admin", "password", "12345678", "qwerty", "letmein",
    "modbus", "gateway", "rs485", NULL,
};

static bool is_strong_password(const char *pw, const char *user)
{
    size_t n = strlen(pw);
    if (n < 8 || n > 31)                  return false;
    if (strcmp(pw, user) == 0)            return false;
    for (int i = 0; weak_passwords[i]; i++)
        if (strcasecmp(pw, weak_passwords[i]) == 0) return false;
    return true;
}
```

Tối thiểu thế. Production có thể thêm:
* Yêu cầu ≥ 1 chữ hoa, 1 số, 1 ký tự đặc biệt.
* So với top-1000 weak passwords list (HIBP).
* Chính sách hết hạn 90 ngày.

### 4.3 Web UI — lock modal

`app.js` thêm: lúc `loadStatus()` đọc `must_change_password` từ JSON, nếu
true thì hiện full-screen overlay form yêu cầu password mới, disable
mọi tab khác.

```js
async function checkLock() {
    const s = await apiGet('/api/status');
    if (s.must_change_password) {
        document.getElementById('lock-overlay').style.display = 'flex';
        return true;
    }
    return false;
}
```

HTML thêm `<div id="lock-overlay">` với form 2 input (new + confirm).

---

## 5. Triển khai — diff

### 5.1 `gw_config.h`

```c
#define CONFIG_VERSION 3   /* was 2 */

typedef struct {
    /* ... */
    uint8_t  must_change_password;   /* +1 B */
} gw_config_t;
```

### 5.2 `gw_config.c::config_set_defaults()`

```c
g.must_change_password = 1;
```

### 5.3 `gw_config.c::config_load()` — bump version handling

Đã có sẵn check version mismatch → overwrite. Không cần đổi gì khác.

### 5.4 `gw_web.c`

Thêm:
* `static bool reject_if_locked(httpd_req_t *req)`
* New URI `POST /api/config/password` → handler `h_post_password`
* `/api/status` thêm field `"must_change_password"`
* Mỗi API handler khác thêm 1 dòng `if (reject_if_locked(req)) return ESP_OK;`

### 5.5 `web/index.html`

Thêm `<div id="lock-overlay" class="lock">` chứa form đổi password.

### 5.6 `web/app.js`

* `checkLock()` chạy đầu mỗi tab switch.
* `submitNewPassword(event)` — gọi `/api/config/password`.

### 5.7 `web/style.css`

Style `.lock` overlay full-screen, z-index cao.

---

## 6. Test scenario

| # | Bước | Kỳ vọng |
|---|---|---|
| 1 | Flash + boot lần đầu | `/api/status` → `must_change_password: true`. Mọi endpoint khác → `423`. Web UI hiện modal đổi password. |
| 2 | POST /api/config/password với `{"new_pass":"abc"}` | `400` — quá ngắn. |
| 3 | POST /api/config/password với `{"new_pass":"admin"}` | `400` — weak password. |
| 4 | POST /api/config/password với `{"new_pass":"S3cur3-G4tew4y"}` | `200`. NVS lưu, cờ → 0. |
| 5 | Bây giờ POST /api/config bình thường | OK. Lưu ý: phải dùng password mới. |
| 6 | Console "config reset" | NVS xoá, `must_change_password` về 1. Reboot. |
| 7 | Reboot lần 2 (đã đổi password) | `must_change_password: false`. Bình thường. |

---

## 7. Edge case & cảnh báo

* **Đang dùng password mặc định + cờ đã = 0** (do migration sai): cũng
  nguy hiểm. Vì thế ở Phase B.3, mọi config v<3 trong NVS sẽ bị reset
  về defaults — bao gồm cờ về 1. Người vận hành sẽ phải đổi password 1
  lần (annoying nhưng đúng).
* **API client (script) đang depend vào `admin/admin`** sẽ bị 423 sau
  khi flash. Document rõ trong CHANGELOG.
* **Forgot new password**? Console serial vẫn cho `config set
  auth_pass <newpw>` (bypass HTTP). Đây là lý do RS-232 console là cứu
  cánh cuối cùng — nên giữ vật lý close lại.

---

## 8. Bài tập

1. Implement password rotation: thêm `auth_pass_set_at_us` (timestamp).
   Sau 90 ngày tự `must_change_password = 1`.
2. Thêm 5 lần sai mật khẩu liên tiếp = lockout 30 phút (đếm trong RAM).
3. Lưu hash PBKDF2 thay vì plaintext trong NVS — tốn ~20 ms compute lúc
   verify nhưng compromise NVS không lộ password thật.
4. Per-IP "first login" prompt: track IP đầu tiên login, cảnh báo khi
   IP mới truy cập.
5. Log audit "password changed by IP X.X.X.X at <time>".

---

## 9. Tóm tắt

| Item | Quyết định |
|---|---|
| New NVS field | `must_change_password : uint8_t` |
| Default | `1` (factory state) |
| Endpoint mở khi locked | `/api/status`, `/api/config/password`, `/`, `/style.css`, `/app.js` |
| Endpoint khác khi locked | `423 Locked` |
| Min password | 8 chars, không khớp username, không khớp top weak list |
| Migration | Bump CONFIG_VERSION 2→3 → tự overwrite từ defaults lần boot đầu |
| UI | Overlay modal trước mọi tab |

> **Tiếp theo (B.4)**: chỉ cho IP nội bộ truy cập — IP allowlist + CIDR
> matching, vẽ thuật toán prefix arithmetic.
