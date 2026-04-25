# Phase B.2 — OTA có chữ ký số (Signed app image)

> Mục tiêu: chỉ chấp nhận firmware được chính chúng ta build & ký. Một file
> `.bin` lạ — dù được upload qua HTTPS đúng tài khoản đúng password — cũng
> sẽ bị bootloader **từ chối**, vì hash không khớp với chữ ký công khai
> đã burn trong device.
>
> Tiếp nối Phase B.1: HTTPS bảo vệ "trên đường dây", **signed OTA** bảo
> vệ "tại nguồn gốc của firmware".

---

## 1. Vấn đề thực tế

Sau khi đã có HTTPS, kẻ tấn công không bắt được password trên dây nữa.
Nhưng vẫn còn 3 kịch bản phá:

1. **Insider attack**. Nhân viên IT có quyền vào VPN nhà máy biết password
   `admin/admin`. Họ build firmware mới, đổi 1 dòng C để mở backdoor, rồi
   `POST /api/ota` qua HTTPS. Gateway hồn nhiên nhận, reboot, chạy code lậu.
2. **Mất laptop chứa firmware gốc**. Laptop nhà thầu bị đánh cắp hoặc trả
   lại không format. Trong đó có file `modbus_gateway.bin`. Kẻ trộm sửa
   binary (patch byte cờ "auth_enabled = false") rồi flash lại — nếu chưa
   ký, bootloader không phân biệt được.
3. **OTA server bị compromise**. Ở Phase E sẽ có "fleet OTA" tự pull về từ
   1 server trung tâm. Nếu server bị hack, attacker đẩy firmware độc cho
   cả hàng trăm gateway cùng lúc.

→ **Bài toán: integrity + authenticity của image firmware.**

Signed OTA giải bằng chữ ký số (digital signature):

| Yêu cầu | Cơ chế |
|---|---|
| Integrity (image không bị sửa) | hash SHA-256 |
| Authenticity (đúng tác giả) | RSA-3072 hoặc ECDSA-P256 sign hash |
| Verification on device | bootloader giữ public key, verify mọi image trước khi nhảy vào |

> ⚠️ HTTPS + Signed OTA giải quyết 2 vấn đề khác nhau. Cần **cả hai**.

---

## 2. Lý thuyết — chữ ký số 5 phút

### 2.1 Hash function

* Input: bytes bất kỳ (firmware ~1 MB).
* Output: 32 bytes (SHA-256) cố định.
* Tính chất:
  - **Deterministic**: cùng input → cùng output.
  - **Avalanche**: đổi 1 bit input → đổi ~50% bit output.
  - **Pre-image resistance**: từ output không suy ngược được input.
  - **Collision resistance**: tìm 2 input cùng output là cực khó (2^128 op).

→ Nhúng vào image: 32 bytes hash đại diện cho toàn bộ firmware.

### 2.2 Public-key signature

```
Tác giả (build server)                Device (bootloader)
       |                                      |
   private key                            public key (đã burn)
       |                                      |
   image -> SHA-256 -> hash                  hash' = SHA-256(image_received)
                          |                   ^
                  sign(hash, priv) = sig      |
                          |                   |
                  ┌─── image + sig ─────►    verify(sig, hash', pub) == true?
                  └─── (truyền qua mạng)         nếu false → từ chối boot
```

### 2.3 RSA-3072 vs ECDSA-P256 (cho Secure Boot v2 ESP32)

| | RSA-3072 (PSS) | ECDSA P-256 |
|---|---|---|
| Cường độ ~ tương đương | 128-bit | 128-bit |
| Sig size | 384 B | 64 B |
| Public-key size | 384 B | 64 B |
| Verify time ESP32 | ~120 ms | ~70 ms |
| ESP32 (cổ điển) hỗ trợ | ✅ Secure Boot v2 | ✅ (ESP-IDF v5+) |
| ESP32-S2/S3/C3 | ✅ | ✅ |

→ **ECDSA-P256** lại thắng cho thiết bị nhúng (giống Phase B.1).

### 2.4 Anti-rollback

Vấn đề: attacker không sửa được image, nhưng có thể flash 1 phiên bản cũ
**đã từng được ký** mà có lỗ hổng đã biết.

Giải: ESP-IDF có 2 cờ:
* `CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK` — bootloader đọc `secure_version`
  trong header app. Nếu thấp hơn version đã từng boot → từ chối.
* `secure_version` được tăng manually mỗi lần fix lỗi an ninh, ghi trong
  `sdkconfig` qua `CONFIG_BOOTLOADER_APP_SECURE_VERSION`.

→ Sẽ bật ở Phase E khi đã có version management nghiêm túc.

---

## 3. Data structures

### 3.1 Header app image (đã ký)

```
┌────────────────────────────────────────┐ <- 0x10000 (ota_0 partition)
│ 0x20  esp_image_header_t (24 B)        │   magic, entry_addr, ...
├────────────────────────────────────────┤
│ esp_app_desc_t (256 B)                 │   version, project_name,
│   - secure_version                     │   build time, sdk version,
│   - app_elf_sha256                     │   ELF SHA, ...
├────────────────────────────────────────┤
│ Section 0 (text)                       │
│ Section 1 (rodata)                     │
│ Section ... (data, bss, ...)           │
├────────────────────────────────────────┤
│ Trailer:                               │
│   1 B     checksum                     │
│   32 B    SHA-256 of everything above  │  <- "image hash"
├────────────────────────────────────────┤
│ Signature block (Secure Boot v2)       │
│   • magic = 0xE7                       │
│   • version                            │
│   • image SHA-256 (lại 32 B)           │
│   • signature ECDSA(...) — 64 B        │
│   • public key (P-256) — 64 B          │
│   • CRC32                              │
│   • padding tới 4 KB                   │
└────────────────────────────────────────┘
```

→ `idf.py build` tự động chèn signature block khi:
* `CONFIG_SECURE_SIGNED_APPS_SCHEME=ECDSA_V2`
* tồn tại file key tại `CONFIG_SECURE_BOOT_SIGNING_KEY` (mặc định
  `secure_boot_signing_key.pem`).

Khi `httpd OTA` ghi binary vào partition `ota_1`, ESP-IDF API
`esp_ota_end()` sẽ verify signature block trước khi cho phép
`esp_ota_set_boot_partition()`.

### 3.2 eFuse — public key digest

Trong **Secure Boot v2**, public key (hoặc 1 cây Merkle gồm tới 3 keys)
được hash và **burn vào eFuse** một-chiều. Sau đó:

* Bootloader đọc digest từ eFuse → so với digest tính lại từ public key
  trong signature block → match thì verify chữ ký.
* Mỗi chip ESP32 có 32 KB eFuse, trong đó vài block dành riêng cho key
  digest (slot `BLOCK_KEY0..2`).
* eFuse là **fuse một chiều** — burn rồi không undo được. Cần test kỹ
  trước khi enable Secure Boot trên chip thật.

### 3.3 Phân biệt 3 mức bảo vệ

| Tính năng | Bật bằng | Hiệu lực |
|---|---|---|
| **Signed app image** | `CONFIG_SECURE_SIGNED_APPS_SCHEME` | Verify lúc OTA. Không cần eFuse. **Khuyến nghị bật ngay**. |
| **Secure Boot v2** | thêm `CONFIG_SECURE_BOOT=y`, burn eFuse | Bootloader cũng được verify. Khoá vĩnh viễn. |
| **Flash Encryption** | `CONFIG_SECURE_FLASH_ENC_ENABLED=y`, burn eFuse | Toàn bộ flash được mã hoá AES-256. Bị nhặt chip cũng không dump được code. |

Phase B.2 này chỉ làm **mức 1** (signed app image). Mức 2-3 là 1 quyết
định "ăn cả ngã về không" với eFuse → dành cho Phase E khi đã chạy ổn
định.

---

## 4. Thuật toán — sinh signing key

```bash
# 1. Sinh ECDSA P-256 private key cho secure-boot v2 (signing app image)
espsecure.py generate_signing_key --version 2 \
        --scheme ecdsa256 secure_boot_signing_key.pem

# 2. Lấy public key (dùng để verify trên các build agent khác nếu cần)
espsecure.py extract_public_key --version 2 \
        --keyfile secure_boot_signing_key.pem secure_boot_pubkey.pem

# 3. Tính eFuse digest (chỉ phải biết khi sau này burn Secure Boot v2)
espsecure.py digest_sbv2_public_key \
        --keyfile secure_boot_signing_key.pem \
        --output sbv2_digest.bin
```

`espsecure.py` đi kèm với ESP-IDF (trong `tools/`).

> 🔒 Đặt `secure_boot_signing_key.pem` **ngoài repo**. Một copy ở:
> * Hardware token (YubiHSM, AWS KMS) cho production fleet.
> * `~/.config/modbus-gw/keys/` cho dev local.
>
> Repo chỉ commit `secure_boot_pubkey.pem` (public, OK).

---

## 5. Triển khai — minimal diff

### 5.1 sdkconfig.defaults

Thêm 4 dòng:
```
CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT=y
CONFIG_SECURE_SIGNED_APPS_ECDSA_V2_SCHEME=y
CONFIG_SECURE_BOOT_SIGNING_KEY="../keys/secure_boot_signing_key.pem"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
```

* `..._NO_SECURE_BOOT=y` = bật signing nhưng KHÔNG đụng eFuse Secure Boot.
* `ECDSA_V2_SCHEME=y` = dùng ECDSA P-256.
* Path key trỏ ra ngoài repo. CI / build server sẽ cung cấp file ở đó.

### 5.2 keys/ folder ở repo

Chỉ commit:
```
keys/
├── README.md                   ← hướng dẫn generate
└── .gitignore                  ← *.pem
```

Tuyệt đối không commit `secure_boot_signing_key.pem`.

### 5.3 OTA handler thay đổi

**Không!** ESP-IDF tự lo phần verify. Hàm `esp_ota_end()` đã call
`esp_secure_boot_verify_signature()` nội bộ khi build có signing scheme.

Chỉ cần đảm bảo trong `gw_ota.c` ta vẫn check return của `esp_ota_end()`:
```c
err = esp_ota_end(handle);
if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
    /* Signature mismatch! */
    snprintf(ota_status.error_msg, sizeof(ota_status.error_msg),
             "image signature invalid");
    ota_status.state = OTA_FAILED;
    return ESP_FAIL;
}
```
→ Phase A code **đã** check `esp_ota_end()` failure đúng cách rồi. Chỉ cần
thêm 1 case message rõ ràng cho người vận hành biết "bị từ chối vì chữ
ký không khớp" thay vì lỗi mơ hồ.

---

## 6. Test sau khi flash

### 6.1 Build firmware đã ký
```bash
idf.py fullclean
idf.py build           # log sẽ có "Signing image with key ..."
ls build/modbus_gateway.bin   # binary đã có signature block 4 KB cuối
```

### 6.2 Upload qua web → phải PASS
```bash
curl -k -u admin:admin -X POST --data-binary @build/modbus_gateway.bin \
     https://192.168.1.50/api/ota
# Device reboot, /api/status sau reboot báo running_partition = ota_1
```

### 6.3 Tự sửa 1 byte → phải FAIL
```bash
cp build/modbus_gateway.bin /tmp/tampered.bin
printf '\xFF' | dd of=/tmp/tampered.bin bs=1 count=1 seek=10000 conv=notrunc

curl -k -u admin:admin -X POST --data-binary @/tmp/tampered.bin \
     https://192.168.1.50/api/ota
# Device từ chối, status = OTA_FAILED, error_msg = "image signature invalid"
```

### 6.4 Build với key khác → phải FAIL
```bash
mv keys/secure_boot_signing_key.pem keys/orig.pem
espsecure.py generate_signing_key --version 2 --scheme ecdsa256 \
        keys/secure_boot_signing_key.pem
idf.py build           # rebuild signed bằng key MỚI
curl -k -u admin:admin -X POST --data-binary @build/modbus_gateway.bin \
     https://192.168.1.50/api/ota
# Device đang chạy bản trước (key cũ) → từ chối image mới
```

> Thực ra ở mức "signed app image, no secure boot" thì device chấp nhận
> **bất kỳ key nào** miễn là binary có chữ ký hợp lệ với public key
> embedded trong **chính image đó**. Để có "chỉ chấp nhận key A" thì
> phải bật Secure Boot v2 (Phase E) — lúc đó key digest mới được pin vào
> eFuse và bootloader so sánh mỗi lần boot.
>
> → Mức 1 này đảm bảo: **không sửa binary giữa đường được**. Mức 2 mới
> đảm bảo: **chỉ ai có private key gốc mới deploy được**.

---

## 7. Rủi ro & cảnh báo

* **Mất `secure_boot_signing_key.pem` = mất khả năng deploy firmware mới**
  cho fleet đã burn key digest. Backup nhiều bản, KMS, ổ cứng cách ly.
* **Thay key mid-fleet** rất phiền: phải build firmware "transition" có
  cả 2 key, rolling deploy.
* **Đừng commit private key**. Sẽ thêm `keys/.gitignore` chặn `*.pem`.
* `idf.py menuconfig → Security features → Enable hardware Secure Boot in
  bootloader` để ý: bật cờ này = **không quay lui được** sau khi flash 1
  device thật.

---

## 8. Bài tập tự làm

1. Build 2 image với 2 secure_version khác nhau, bật anti-rollback. Quan
   sát bootloader log lúc thử downgrade.
2. Dùng `espefuse.py summary` xem các block eFuse đang free trên device.
3. So sánh kích thước image trước / sau khi enable signing
   (`du -h build/modbus_gateway.bin`). Tính tỷ lệ overhead.
4. Viết script CI (GitHub Actions) tự build + ký, upload artefact.
   Lưu ý: signing key ở GitHub Secrets, không commit.
5. Đọc spec `Secure Boot v2` ở
   <https://docs.espressif.com/projects/esp-idf/en/v5.2/esp32/security/secure-boot-v2.html>
   — note 3 điểm khác biệt so với Secure Boot v1.

---

## 9. Tóm tắt

| Mục | Quyết định |
|---|---|
| Scheme | ECDSA P-256, Secure Boot v2 format |
| eFuse Secure Boot | **Chưa bật** (Phase E sau khi ổn định) |
| Anti-rollback | Cờ đã bật, `secure_version` quản lý ở Phase E |
| Key location | Ngoài repo, `~/.config/modbus-gw/keys/` cho dev |
| OTA handler change | Chỉ thêm message "signature invalid" cho `OTA_FAILED` |
| Effect ngay sau Phase B.2 | Image bị sửa trên đường = bootloader từ chối |

---

> **Tiếp theo (B.3)**: ép đổi password lần đầu, không cho dùng `admin/admin`
> sau lần boot đầu tiên — kèm 1 chương ngắn về security UX và state
> machine cờ `must_change_password` trong NVS.
