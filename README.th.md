<div align="center">

# ZVE10-Plugin

**ปลั๊กอินเสริมขนาดเบาสำหรับกล้อง Sony ZV-E10 รุ่นแรก (`ILCE-ZV-E10`) เพื่อปลดล็อกฟีเจอร์การใช้งานขั้นสูง**

ไม่ทำลายระบบเดิม · เมนูโปร่งแสงเรียบง่าย · คืนค่าโรงงานได้ทันที

<p>
  <img src="https://img.shields.io/badge/Camera-Sony%20ZV--E10%20(Gen%201)-black?style=flat-square" height="20" alt="กล้องที่รองรับ">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue?style=flat-square" height="20" alt="GPL-3.0 License"></a>
  <a href="https://nolan2628.github.io/ZVP-Share/"><img src="https://img.shields.io/badge/ZVP--Share-Looks%20%26%20Poses%20Hub-2563eb?style=flat-square" height="20" alt="ZVP-Share คลังฟิลเตอร์และท่าโพส"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/stargazers"><img src="https://img.shields.io/github/stars/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/issues"><img src="https://img.shields.io/github/issues/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Issues"></a>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Community-5865F2?style=flat-square&logo=discord&logoColor=white" height="20" alt="Discord"></a>
  <a href="#สนับสนุนโครงการ"><img src="https://img.shields.io/badge/Sponsor-Token%20Support-ff69b4?style=flat-square&logo=githubsponsors&logoColor=white" height="20" alt="สนับสนุนโครงการ"></a>
</p>

[English](README.en.md) · [简体中文](README.md) · [Tiếng Việt](README.vi.md) · [日本語](README.ja.md) · **ภาษาไทย**

[ฟีเจอร์ทั้งหมด](#-ฟีเจอร์ทั้งหมด) · [เริ่มต้นใช้งาน](#-เริ่มต้นใช้งาน) · [ปุ่มลัดและท่าทาง](#-ปุ่มลัดและท่าทาง) · [คู่มือและเครื่องมือสร้างคอนเทนต์](#-คู่มือและเครื่องมือสร้างคอนเทนต์) · [ZVP-Share คลังฟิลเตอร์และท่าโพส](https://nolan2628.github.io/ZVP-Share/) · [ชุมชน](#-ชุมชน) · [สนับสนุนโครงการ](#สนับสนุนโครงการ)

</div>

---

## ✨ ฟีเจอร์ทั้งหมด

> [!NOTE]
> รองรับเฉพาะ **Sony ZV-E10 รุ่นแรก (`ILCE-ZV-E10`)** เท่านั้น (ทดสอบแล้วบนเฟิร์มแวร์ `2.02 / 2.03` ไม่รองรับ ZV-E10 II) ฟีเจอร์ที่มีเครื่องหมาย ✅ ผ่านการทดสอบบนเครื่องจริงแล้วทั้งหมด

| หมวดหมู่ | ฟีเจอร์หลัก | สถานะ | คำอธิบายสั้นๆ |
| :---: | :--- | :---: | :--- |
| **หน้าต่างซ้อน** | **ลิ้นชักฟิลเตอร์ปัดซ้าย** | ✅ | ฝังแพ็กฟิล์มในตัว 2 ชุด (V2 67 แบบ & V1 56 แบบ ไม่ต้องใช้การ์ด SD), ปรับจูนสด 9 ค่า, นำเข้า `.zplook` จากการ์ด SD และใช้งานร่วมกับ [ZVP-Share](https://nolan2628.github.io/ZVP-Share/) |
| **จอภาพ** | **ไกด์ท่าโพสลายเส้น (Pose Guide)** | ✅ | ปัดจากขอบขวาเพื่อซ้อนลายเส้นบนหน้าจอ จัดกลางกรอบ 16:9 หลบแถบข้อมูลล่าง สลับแพ็ก `.zppose` เปลี่ยน 5 มุมกล้อง ดูคลัง `2×3` กลับด้าน หมุนได้ 4 ทิศทาง พร้อมโหลดและรวมแพ็กจาก [ZVP-Share](https://nolan2628.github.io/ZVP-Share/) |
| **จอภาพ** | **ปรับสีจอ LCD / กรอบสัดส่วน** | ✅ | แผงปรับสีจอโปร่งแสง (แก้สีเฉพาะจอหลัง ไม่มีผลต่อไฟล์ภาพจริง) พร้อมกรอบสัดส่วน 12 แบบและเส้นกฎสามส่วน |
| **จอภาพ** | **LUT จอ / พาเลตต์สี / กรอบ AF** | ✅ | แปลงสีมอนิเตอร์ Log/HLG, กด `Fn` ค้างเปิดพาเลตต์สี/WB 2 มิติจบหลังกล้อง และแสดงกรอบจุดโฟกัสตอนดูภาพเดี่ยว |
| **ภาพ** | **4.9K Oversampling & Full-FOV Binning** | ✅ | ปลดล็อก 4.9K Oversampling (1080p `8/10bit 4:2:2`, 4K 150M) และ 1080p `3×3` Full-FOV Binning ลดอาการ Rolling Shutter ทำงานใน RAM ไม่เขียนทับ Flash |
| **ภาพ** | **ชัตเตอร์ปลอดภัย (Safety Shutter)** | ✅ | รักษาความเร็วชัตเตอร์ต่ำสุดของภาพนิ่งตามทางยาวโฟกัสเทียบเท่าแบบเรียลไทม์ (แยกอิสระจากโหมดวิดีโอ) |
| **เครื่องมือ** | **คร่อมโฟกัส / คร่อมฟิล์ม / ภาพซ้อน** | ✅ | ถ่ายคร่อมโฟกัสอัตโนมัติ, ถ่ายคร่อมฟิล์ม 2/3 ภาพใน RAM และถ่ายภาพซ้อนในกล้องพร้อมภาพเงาโปร่งแสงและคงค่า EXIF |
| **เครื่องมือ** | **เสียงชัตเตอร์กำหนดเอง** | ✅ | เสียงในตัว + นำเข้าไฟล์ `.WAV` จากการ์ด SD รองรับเสียงทุกเฟรมตอนถ่ายรัว พร้อมหน้าต่างสลับด่วนมุมซ้ายบน |
| **ควบคุม** | **แป้นหมุนโหมดเสมือน / ก้านซูม / ข้าม S&Q / สัมผัสเต็มระบบ** | ✅ | ตั้งค่าก้านซูม W/T ได้ 24 ฟังก์ชัน, แป้นหมุนโหมดเสมือน (สลับ P/A/S/M และ PP ทันที), **ข้ามโหมด S&Q (สลับภาพนิ่ง↔วิดีโอตรงโดยไม่ตัด Timecode)**, ปิด/เปิดท่าทางปัดขอบจอ และแตะเมนู MENU/Fn/ดูภาพเดิมได้เต็มระบบ |
| **ระบบ** | **กลับจอ 180° / 5GHz Wi-Fi / รีเซ็ตปลอดภัย** | ✅ | หมุนเมนูตามจอเซลฟี่ 180° อัตโนมัติ, สลับ 5GHz Wi-Fi (มาตรฐานจีน) ในแตะเดียว และรีเซ็ตค่าโรงงานด้วยการแตะ 2 ครั้ง |
| — | **Super Burst** | 🚧 | อยู่ในแผนพัฒนา |
| — | **[UI ใหม่](https://github.com/nolan2628/ZVE10-Astra-Public)** | 🚧 | กำลังพัฒนา (รองรับ Creator App) |

---

## 🚀 เริ่มต้นใช้งาน

### วิธีที่ 1: ติดตั้งด้วยผู้ช่วย AI Agent (แนะนำ)
ไม่จำเป็นต้องคล่องบรรทัดคำสั่ง เพียงต่อกล้องผ่านสาย USB (ตั้งค่าเป็น **Mass Storage**) แล้วให้ผู้ช่วย AI ของคุณ (Antigravity / Claude Code / Cursor ฯลฯ) อ่านไฟล์ต่อไปนี้:
- **คู่มือและกฎความปลอดภัยหลัก**: [`AGENTS.md`](AGENTS.md)
- **Skill สำหรับติดตั้งและแก้ปัญหา**: [`.agents/skills/zve10-plugin-install/SKILL.md`](.agents/skills/zve10-plugin-install/SKILL.md)

AI Agent จะดาวน์โหลดไบนารีรุ่น **Full (`full`)** หรือ **Lite (`lite`)** ภาษาไทย (`libzve10plugin-full-th.so` / `libzve10plugin-lite-th.so` รองรับครบ 5 ภาษา `zh / en / vi / ja / th` หรือปรับเลือกโมดูลออนไลน์ผ่าน **Actions -> Custom Plugin Build**) จาก **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** พร้อมตรวจ SHA256/ABI ตรวจสุขภาพกล้อง ส่งไฟล์ เปิดใช้งาน และเช็กล็อกทีละขั้นตอนอย่างปลอดภัย

### วิธีที่ 2: ติดตั้งผ่าน USB ด้วยตนเองหรือคอมไพล์จากซอร์สโค้ด
- **ข้อควรรู้สำหรับ Windows ครั้งแรก**: ดาวน์โหลด [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe) และติดตั้งไดรเวอร์ **`libusbK`** ให้ทั้งโหมด Mass Storage (`054C:0D95`) และโหมดบริการ Sony (`054C:0336`) หากหน้าจอกล้องขึ้นข้อความ **"Check the connected device"** ระหว่างเชื่อมต่อถือเป็นเรื่องปกติ **ห้ามถอดสาย USB ออกเด็ดขาด**
- หากต้องการคอมไพล์เวอร์ชันภาษาไทยเองบน Linux / WSL2:
  ```bash
  cmake -S . -B build-arm-th -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_TH=ON
  cmake --build build-arm-th -j
  ```
- ดูคำสั่งติดตั้งเต็มรูปแบบ การถอนการติดตั้ง การรันยูนิตเทสต์ และการครอสคอมไพล์ได้ที่ **[คู่มือนักพัฒนา (ภาษาอังกฤษ)](docs/developer-guide.en.md)** · [ภาษาจีน](docs/developer-guide.md)

### ความปลอดภัยและการคืนค่าเดิมทันที
1. **ถอดการ์ด = กล้องเดิม 100%**: หากเปิดกล้องโดยไม่มีการ์ด SD ปลั๊กอินจะไม่ทำงานและบูตระบบเดิมทั้งหมด
2. **สวิตช์ไฟล์บนการ์ด SD (`ZVP_OFF` / `ZVP_UNINSTALL`)**: สร้างไฟล์เปล่าชื่อ `ZVP_OFF` ที่รูทการ์ดเพื่อปิดปลั๊กอินชั่วคราว หรือสร้าง `ZVP_UNINSTALL` แล้วเปิดกล้องหนึ่งครั้งเพื่อถอนการติดตั้งและคืนค่า NVRAM โดยไม่ต้องใช้คอมพิวเตอร์
3. **รีเซ็ตปลอดภัยในกล้อง**: เข้าเมนู **ระบบ -> รีเซ็ตปลอดภัย** แล้วแตะยืนยัน 2 ครั้งภายใน 3 วินาทีเพื่อคืนค่าเริ่มต้นทั้งหมด

> [!CAUTION]
> **ข้อจำกัดความรับผิดชอบ**: ปลั๊กอินนี้เป็นโครงการทดลองที่ไม่เป็นทางการ สำหรับ Sony ZV-E10 รุ่นแรก (`ILCE-ZV-E10`) เท่านั้น กรุณาสำรองการตั้งค่าก่อนใช้งาน ผู้ใช้เป็นผู้รับผิดชอบความเสี่ยงทั้งหมดด้วยตนเอง

---

## 🎮 ปุ่มลัดและท่าทาง

| ท่าทาง / ปุ่มกด | ฟังก์ชัน | หมายเหตุ |
| :--- | :--- | :--- |
| **กดปุ่ม `C1`** | เปิด / ปิดเมนูหลักของปลั๊กอิน | เปลี่ยนเป็นกดค้าง `>=500ms` กันกดพลาดได้ในหน้า **ควบคุม** |
| **ปัดจากขอบซ้ายไปขวา** | เปิด **ลิ้นชักฟิลเตอร์** | ไม่ขัดจังหวะการกดชัตเตอร์ เปิด/ปิดได้ในหน้า **ควบคุม** |
| **ปัดจากขอบขวาไปซ้าย** | เปิด / ปิด **ไกด์ท่าโพส** | จัดกลางกรอบ 16:9 เปิด/ปิดได้ในหน้า **ควบคุม** |
| **กดปุ่ม `Fn` ค้าง (`>=500ms`)** | เปิด **พาเลตต์สี / WB 2 มิติ** | ส่งผลต่อไฟล์ภาพทันที ปิดได้ในหน้า **ควบคุม** |
| **ก้านซูม / กดปุ่มกลางค้าง** | **แป้นหมุนโหมดเสมือน** และอีก 24 ฟังก์ชัน | ตั้งค่าแยกฝั่ง W / T ได้อิสระในหน้า **ควบคุม** |

---

## 📚 คู่มือและเครื่องมือสร้างคอนเทนต์

| สิ่งที่คุณต้องการทำ | คู่มือ / Agent Skill |
| :--- | :--- |
| อ่านวิธีใช้งานฟีเจอร์ทั้งหมด โครงสร้างโฟลเดอร์บน SD และสเปก | **[คู่มือผู้ใช้ (ภาษาอังกฤษ)](docs/user-guide.en.md)** · [ภาษาจีน](docs/user-guide.md) |
| ติดตั้งผ่านคำสั่ง USB ถอนการติดตั้ง คอมไพล์เอง และดูโครงสร้างโค้ด | **[คู่มือนักพัฒนา (ภาษาอังกฤษ)](docs/developer-guide.en.md)** · [ภาษาจีน](docs/developer-guide.md) |
| เทรนฟิลเตอร์ `.zplook` เองจาก `.cube` / `.xmp` / `.dcp` หรือคู่ภาพอ้างอิง | **[Skill เทรนฟิลเตอร์](.agents/skills/zve10-look-train/SKILL.md)** · [ZVP-Share](https://nolan2628.github.io/ZVP-Share/) |
| สร้างแพ็กท่าโพส 5 มุม `.zppose` ด้วย AI วาดใหม่จากรูปจริง หรือ `--from-photo` | **[Skill สร้างและแพ็กท่าโพส](.agents/skills/zve10-pose-pack/SKILL.md)** · [ZVP-Share](https://nolan2628.github.io/ZVP-Share/) |
| เจาะลึกสถาปัตยกรรมแป้นหมุนโหมดเสมือน ท่อสี หรือข้อกำหนด UI 640×480 | [Virtual Mode Dial](docs/virtual-mode-dial.md) · [Color Pipeline Map](docs/zve10_color_pipeline_map.md) · [DESIGN.md](DESIGN.md) |

---

## 🤝 ชุมชน

มีข้อเสนอแนะ ไอเดียฟีเจอร์ใหม่ หรือพบปัญหาการใช้งาน? มาพูดคุยกันได้ที่ Discord:

<p>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Join%20Community-5865F2?style=for-the-badge&logo=discord&logoColor=white" height="28" alt="Discord"></a>
</p>

---

## สนับสนุนโครงการ

หากโครงการนี้เป็นประโยชน์ต่อการวิจัยวิศวกรรมย้อนกลับกล้อง Sony หรือการพัฒนาปลั๊กอินของคุณ สามารถร่วมสนับสนุนค่าพัฒนา อุปกรณ์ทดสอบ และ **ค่า AI Token** ผ่าน WeChat Pay หรือ Alipay ได้ที่นี่:

| WeChat Pay | Alipay |
| :---: | :---: |
| <img src="docs/assets/sponsor-wechat.jpg" width="220" alt="WeChat Sponsor"> | <img src="docs/assets/sponsor-alipay.jpg" width="220" alt="Alipay Sponsor"> |

---

## 🙏 ขอขอบคุณโครงการโอเพนซอร์ส

โครงการนี้ต่อยอดจากงานวิจัยและซอร์สโค้ดของชุมชนต่อไปนี้:

| โครงการ | สัญญาอนุญาต | ส่วนที่อ้างอิง |
| :--- | :---: | :--- |
| [Erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) | `GPL-3.0` | การเข้ารหัสเสียงชัตเตอร์ Sony ไฟล์ตัวอย่าง WAV และแนวทางท่อสี/ฟิลเตอร์ |
| [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public) | `MIT` | พื้นฐานการวาดโอเวอร์เลย์และการรับอินพุตปุ่ม/สัมผัสบน ZV-E10 |
| [dino2048/ZV-E10-5GHz-WiFi-Unlock](https://github.com/dino2048/ZV-E10-5GHz-WiFi-Unlock) | `MIT` | แนวทางปลดล็อกย่านความถี่และช่องสัญญาณ 5GHz Wi-Fi บน ZV-E10 รุ่นแรก |
| [ivica00/bionz-x-research](https://github.com/ivica00/bionz-x-research) | `MIT` | ระบบสัมผัสเมนู MENU/Fn เดิม (`MTF2`), Oversampling / 10-bit 4:2:2 / เพิ่มบิตเรต (`HdComp0` / `Cine422` / `BitrateBoost`) และ Mode 10 Full-FOV Binning (`OpenGate32`) |
| [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | `See repo` | เครื่องมือดีบัก USB ส่งไฟล์ และรีสตาร์ท ZV-E10 (`third_party/camtool`) |
| [ma1co/Sony-PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE) | `MIT` | ไลบรารีรับรองสิทธิ์และเชื่อมต่อ USB MSC/Senser (`third_party/pmca`) |
| [lvgl/lvgl](https://github.com/lvgl/lvgl) | `MIT` | ไลบรารี GUI แบบฝังตัวขนาดเบาที่ขับเคลื่อนเมนูปลั๊กอิน |

---

<div align="center">
โค้ดและเอกสารต้นฉบับเผยแพร่ภายใต้ <a href="LICENSE">GNU GPLv3</a> · ส่วนประกอบบุคคลที่สามยังคงอยู่ภายใต้ <a href="THIRD_PARTY_LICENSES.md">THIRD_PARTY_LICENSES.md</a> และสัญญาอนุญาตของแต่ละโครงการ
</div>
