# ESP32-S3 E-Ink Book & GIF Player (ESP-IDF)

Dự án máy đọc sách điện tử (eBook Reader) & trình phát hoạt ảnh GIF trên **ESP32-S3** kết hợp màn hình **Waveshare 1.54" e-Paper (200×200, SSD1681)**, viết hoàn toàn bằng **ESP-IDF v6.1 (Native C)** và **FreeRTOS**.

---

## Tính năng chính
- **Wi-Fi STA + AP song song (`wifi_mgr`)**:
  - Phát AP mặc định `ESP32S3-EInk` (mật khẩu `12345678`, IP `192.168.4.1`) đồng thời kết nối Wi-Fi router (STA) với cơ chế tự động kết nối lại (exponential backoff).
  - Hỗ trợ **Scan Wi-Fi** trực tiếp trên Web UI và tự động hiển thị địa chỉ IP lên màn hình E-Ink sau khi kết nối thành công.
- **Web UI quản lý đa thiết bị (`web_server` + `web_ui.html`)**:
  - **Dashboard**: Theo dõi trạng thái Wi-Fi, Internal SRAM, PSRAM, dung lượng lưu trữ, xung SPI, thời gian refresh và phân vùng OTA.
  - **File Manager**: Upload file `.pdf` / `.gif` theo từng chunk `4 KB` trực tiếp xuống flash (không nạp toàn bộ file vào RAM), kiểm tra header magic (`%PDF-`, `GIF87a`/`GIF89a`) và giới hạn dung lượng trống.
  - **PDF Reader (2 chế độ)**:
    - **PDF.js trên trình duyệt**: Render đầy đủ tiếng Việt có dấu & bố cục gốc thành khung hình `200×200` 1-bit đẩy qua `POST /api/display/frame1bit`; hỗ trợ chế độ **Chữ lớn Tiếng Việt (Reflow)** tự động ngắt dòng/chia trang nhỏ và chế độ **Layout Zoom + Pan (◀ ▲ ▼ ▶)**.
    - **On-Device PDF Engine (`pdf_engine`)**: Đọc trực tiếp PDF chuẩn ASCII/FlateDecode trên ESP32 bằng `miniz` ROM (`tinfl`), lưu vị trí trang đang đọc vào **NVS** qua các lần khởi động lại.
  - **GIF Player (`gif_decoder`)**:
    - Giải mã LZW từng frame từ file stream trong PSRAM, xử lý `disposal == 2`, Bayer 4×4 dithering, cập nhật cả thanh ghi `0x26` (Previous RAM) + `0x24` (New RAM) trên SSD1681 để khử bóng mờ, đồng bộ tốc độ thời gian thực (Frame-Skip Sync) và Full Refresh định kỳ.
  - **OTA Update (`ota_mgr`)**: Upload `.bin` trực tiếp từ Web UI, kiểm tra magic header, ghi vào phân vùng `ota_0`/`ota_1` không hoạt động, hỗ trợ **Rollback** tự động nếu firmware mới khởi tạo lỗi.

---

## Kiến trúc phần mềm & Tối ưu phần cứng
- **SPI DMA & Ngắt BUSY (`epd_ssd1681`, `display_mgr`)**:
  - Sử dụng `SPI2_HOST` @ **20 MHz**, `spi_device_queue_trans()` với framebuffer `5000` bytes nằm trong **DMA-capable Internal SRAM** (`MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`).
  - Chờ chân `BUSY` bằng ngắt cạnh xuống (`GPIO_INTR_NEGEDGE`) + Semaphore thay vì polling.
  - Chỉ duy nhất task `display_mgr` (Core 1, priority 5) được quyền truy cập SPI/EPD.
- **Quản lý bộ nhớ (`mem_mgr`)**:
  - **Internal SRAM**: Stack tác vụ thời gian thực, buffer SPI DMA (`s_fb`, `s_prev_fb`), buffer stream HTTP.
  - **8 MB Octal PSRAM (80 MHz)**: Canvas grayscale `200×200` (`40 KB`), buffer giải nén PDF (`256 KB`), từ điển LZW & canvas GIF, cache block 64 KB cho FATFS.
- **Hệ thống tệp `64 KB-block FATFS` (`storage_mgr`)**:
  - Phân vùng `storage` (~9.8 MB) sử dụng driver `ff_diskio_register` tùy biến với cache 64 KB trong PSRAM, tương thích hoàn toàn với cơ chế xóa block 64 KB của chip flash **Spansion S25FL128S** (`01:2018`) và bảo toàn dữ liệu khi OTA.

---

## Sơ đồ kết nối phần cứng
| Waveshare 1.54" e-Paper | Chức năng | ESP32-S3 GPIO |
|---|---|---|
| `VCC` | 3.3V | `3V3` |
| `GND` | Ground | `GND` |
| `DIN` | SPI MOSI | `GPIO 11` |
| `CLK` | SPI SCLK | `GPIO 12` |
| `CS` | Chip Select | `GPIO 10` |
| `DC` | Data / Command | `GPIO 9` |
| `RST` | Reset | `GPIO 8` |
| `BUSY` | Busy Input | `GPIO 16` |

---

## Bảng phân vùng (`partitions.csv` — 16 MB Flash)
| Tên | Loại | Offset | Kích thước | Mục đích |
|---|---|---|---|---|
| `nvs` | data/nvs | `0x9000` | 24 KB | Cấu hình Wi-Fi, cài đặt GIF, vị trí trang sách |
| `otadata` | data/ota | `0xf000` | 8 KB | Trạng thái boot & rollback OTA |
| `phy_init` | data/phy | `0x11000` | 4 KB | Dữ liệu hiệu chuẩn RF |
| `ota_0` | app | `0x20000` | 3 MB | Firmware slot 0 |
| `ota_1` | app | `0x320000` | 3 MB | Firmware slot 1 |
| `storage` | data/fat | `0x620000` | ~9.8 MB | Lưu trữ file `.pdf` / `.gif` |

---

## Cấu trúc thư mục
```text
├── CMakeLists.txt
├── partitions.csv
├── sdkconfig.defaults
└── main/
    ├── CMakeLists.txt
    ├── main.c                  # Khởi tạo hệ thống & khôi phục trạng thái đọc
    ├── epd_ssd1681.c / .h      # Driver SSD1681 tối ưu SPI DMA 20MHz & anti-ghosting
    ├── core/
    │   ├── mem_mgr.c / .h      # Quản lý pool Internal DMA SRAM & PSRAM
    │   ├── storage_mgr.c / .h  # Driver 64KB-block FATFS + NVS settings/reading state
    │   ├── display_mgr.c / .h  # Task điều phối hiển thị & Bayer 4x4 dithering
    │   └── sys_monitor.c / .h  # Giám sát heap, PSRAM, SPI/refresh & task health
    ├── net/
    │   ├── wifi_mgr.c / .h     # Wi-Fi APSTA, auto-reconnect, scan & hiển thị IP
    │   └── ota_mgr.c / .h      # OTA streaming, kiểm tra image & rollback
    ├── media/
    │   ├── pdf_engine.c / .h   # Streaming PDF parser & ROM miniz FlateDecode
    │   ├── gif_decoder.c / .h  # Incremental LZW GIF87a/89a decoder
    │   └── media_mgr.c / .h    # Worker điều phối PDF/GIF & frame-skip sync
    └── web/
        ├── web_server.c / .h   # HTTP server, REST API & chunked upload/OTA
        └── web_ui.html         # Giao diện Web responsive + tích hợp PDF.js
```

---

## Build, Flash & OTA
```powershell
. C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1
idf.py build
idf.py -p COM13 flash monitor
```
*(Nếu dùng `esptool` trực tiếp trên chip flash Spansion S25FL128S, xóa vùng app trước khi ghi: `esptool --chip esp32s3 -p COM13 erase-region 0x20000 0x100000`.)*

### Cập nhật OTA không dây
1. Kết nối Wi-Fi `ESP32S3-EInk` (`192.168.4.1`) hoặc IP STA hiển thị trên màn hình E-Ink.
2. Mở tab **OTA** → chọn `build/esp32s3_eink.bin` → bấm **Flash Firmware (.bin)**.
