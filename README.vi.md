# ZVE10-Plugin cho Sony ZV-E10 đời đầu

[English](README.en.md) · [简体中文](README.md) · **Tiếng Việt** · [日本語](README.ja.md) · [ภาษาไทย](README.th.md)

Plugin bổ sung bảng chỉnh màu, điều khiển cảm ứng, khung bố cục và âm màn trập cho Sony ZV-E10 đời đầu (`ILCE-ZV-E10`). Bản Việt hóa dịch các menu và thông báo của plugin. Menu gốc của Sony dùng ngôn ngữ đã chọn trên máy.

## Dùng giao diện

- Nhấn **C1** để mở hoặc đóng menu chính Bento gồm **5 thẻ trên cùng (`Màn / Ảnh / Công / Phím / Hệ`)**. Ở màn hình ngắm chụp, **vuốt từ cạnh trái sang phải** để mở nhanh **ngăn kéo Bộ lọc**, và **vuốt từ cạnh phải sang trái** để bật/tắt **Dáng mẫu (Pose Guide)** (cả hai không làm gián đoạn nút chụp S1/S2). Trong thẻ **Phím**, có thể đổi C1 sang chế độ nhấn giữ, bật/tắt **Vuốt trái LUT**, **Vuốt phải Dáng**, cảm ứng Menu/Fn gốc, **Vòng chế độ ảo** (cần zoom / giữ nút giữa) và gán 24 chức năng cho **Cần zoom** W/T.
- Trong **ngăn kéo Bộ lọc**, tích hợp sẵn cả **Gói V2 (mặc định, 56 mẫu hiệu chuẩn mới)** lẫn **Gói V1 (cổ điển 56 mẫu)** ngay trong plugin (chuyển đổi không cần thẻ nhớ trong mục **SD** và tự lưu qua lần khởi động lại), hỗ trợ 9 thanh tinh chỉnh (`Drag-to-Peek`, chạm giữ/đặt lại) hoặc mở thẻ **SD** để nhập tệp `.zplook` từ `/ZVP/` trên thẻ SD hay `/setting/zvp/bundles/` trên máy (tải thêm bộ lọc & gói dáng tại [ZVP-Share](https://nolan2628.github.io/ZVP-Share/)).
- Trong thẻ **Màn** (`Hiển thị`): cân chỉnh màn hình LCD qua **bàn chỉnh màu trong suốt** (**BH** và **TP** là bão hòa và tương phản, chỉ tác động màn hình), mở **bàn chọn Khung tỷ lệ** (12 khung & lưới 1/3), bật **Dáng mẫu** (lớp phủ nét vẽ căn giữa khung 16:9 tránh thanh thông số dưới, 2 thanh nổi trên/dưới đổi gói `.zppose` trong `/ZVP/POSES/`, đổi 5 góc chụp, lưới xem trước `2×3`, lật gương, xoay 4 chiều, 4 màu/độ mờ; đóng gói bằng `tools/pack_pose_bundle.py`), chuyển **LUT Xem** (Log/HLG), mở **Bảng màu** (giữ **Fn** ngoài màn hình chụp) và bật/tắt **Khung AF** khi xem lại ảnh đơn (`0x2027`/`0x2037`, bảo vệ xóa ảnh và RAW+JPEG).
- Trong thẻ **Ảnh**: chỉnh **Lấy mẫu video** (**4.9K -> HD/4K** hoặc **Gộp HD 3×3** giữ góc nhìn 1.00× giảm méo rolling shutter; phát lại trên máy hỗ trợ `8bit 420`, `422` xem trên PC) và **Tốc độ an toàn**.
- Trong thẻ **Công**: điều khiển **Chụp chồng nét** (Focus Bracket), **Chụp dải màu** (Film Bracket), **Phơi sáng kép** (Double Exposure) và chọn/nghe thử **Âm thanh màn trập**.
- Trong thẻ **Hệ**: bật/tắt tự xoay 180°, **Wi-Fi 5GHz (CN)**, kiểm tra trạng thái thẻ nhớ và **Khôi phục gốc** an toàn.

## Tự tạo bộ lọc `.zplook` & gói dáng `.zppose`

- **Huấn luyện bộ lọc màu (`.zplook`)**: dùng `tools/train_zve10_look.py` (hỗ trợ `--cube` / `--xmp` / `--dcp` / `--pairs-dir`, tùy chọn `--warm-cube` + `--wb-telemetry` cho Stage 3 đa nhiệt độ màu) và đóng gói bằng `tools/pack_zplook.py bundle` (tối đa 64 mẫu/gói), chép vào `/ZVP/` trên thẻ SD. Chi tiết quy chuẩn thẻ màu 96 ô (sRGB/6500K) và ngưỡng kiểm định ΔE xem tại [`.agents/skills/zve10-look-train/SKILL.md`](.agents/skills/zve10-look-train/SKILL.md).
- **Tạo & đóng gói dáng mẫu (`.zppose`)**: tải sẵn hoặc gộp gói dáng trực tuyến tại [ZVP-Share](https://nolan2628.github.io/ZVP-Share/), hoặc tự tạo bằng cách **tạo nét vẽ 3D từ văn bản bằng AI**, **dùng AI vẽ lại dáng từ ảnh chân dung thật** (lọc sạch nền/bóng và mở rộng đủ 5 góc), tách nét cục bộ từ ảnh thật (`--from-photo`), hoặc dùng nét vẽ có sẵn (`#FFFFFF`, viền ngoài đen đậm + nét cấu trúc 3D xám nhạt); đóng gói bằng `tools/pack_pose_bundle.py pack` với hậu tố `_front / _diag / _side / _high / _low / _back`, kiểm tra `verify --upright` và giữ mỗi gói `<= 512 KiB` trong `/ZVP/POSES/`. Chi tiết mẫu prompt AI xem [`.agents/skills/zve10-pose-pack/SKILL.md`](.agents/skills/zve10-pose-pack/SKILL.md).

## Tải bản dựng sẵn hoặc biên dịch bản tiếng Việt

Bản tiếng Việt hiện có sẵn gói dựng sẵn trên **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** (`libzve10plugin-full-vi.so` / `libzve10plugin-lite-vi.so`), hoặc tùy chỉnh trực tuyến qua **Actions -> Custom Plugin Build**. Nếu muốn tự biên dịch từ mã nguồn trên Linux hoặc WSL2, chuẩn bị môi trường ARM của dự án theo [hướng dẫn dành cho nhà phát triển](docs/developer-guide.en.md) (xem thêm [hướng dẫn sử dụng chi tiết](docs/user-guide.en.md)), rồi chạy các lệnh sau từ thư mục gốc của repo.

```sh
cmake -S . -B build-arm-vi -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_VI=ON
cmake --build build-arm-vi -j
```

Thư viện được tạo tại `build-arm-vi/libzve10plugin.so` (hoặc truyền `--so <đường_dẫn_file_release>` cho `probe_zve10_runtime.py`). Ba cỡ phông tiếng Việt đã có sẵn trong mã nguồn.

Để kiểm tra trên máy tính, chạy bộ kiểm thử chung và hai bộ kiểm thử giao diện.

```sh
cmake -S . -B build-host -DZVP_BUILD_HOST_TESTS=ON
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure
```
