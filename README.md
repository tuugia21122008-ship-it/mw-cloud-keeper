---
title: MW Cloud Keeper
emoji: ⚡
colorFrom: blue
colorTo: green
sdk: docker
app_port: 7860
---

MiniWorld 24/7 Headless Cloud Room Keeper (C++17).

- Secret bat buoc: `MW_BOT_POOL_JSON` (dan noi dung `mw_bot_pool.json` — bot tu dong ghim co dinh duy nhat Acc #1 dau tien de treo phong, khong xoay sang acc 2..N va khong tu tao acc khach).
- Bien tuy chon:
  - `MW_TARGET_PER_MAP`: so phong giu moi map (mac dinh `10`).
  - `MW_PRESET_KEY`: `both_main`, `hat_main`, hoac `chat_main`.
  - `MW_MAX_PLAYER`: gioi han nguoi moi phong (mac dinh `6`).
  - `MW_SELF_UIN`: UID chinh cua ban (mac dinh `1320892358`) de khong tao trung khi mo PC.
  - `MW_PASSWORD`: mat khau phong Cloud (de trong neu mo cong khai).
  - `MW_ACTION`: `keep` (mac dinh, treo 24/7) hoac `close_owned` (dong toan bo phong thuoc pool/`MW_SELF_UIN` qua `/v2/room/close`, tuong duong `--close-owned`).

Trien khai GitHub Actions (mien phi khong gioi han phut voi repo Public nho giu acc trong Secrets, hoac 2000 phut/thang voi repo Private):
1. Tao repo tren GitHub, day thu muc `cloud_deploy` nay len (file `.gitignore` da chan san `mw_bot_pool.json`).
2. Vao `Settings -> Secrets and variables -> Actions -> New repository secret`:
   - Name: `MW_BOT_POOL_JSON`
   - Secret: dan noi dung `..\mw_bot_pool.json`.
3. Vao `Settings -> Actions -> General -> Workflow permissions`: chon `Read and write permissions`.
4. Vao tab `Actions -> MiniWorld 24/7 Cloud Keeper -> Run workflow`. Moi 5h30p job tu goi job tiep theo + cron canh gac moi 30 phut.

Trien khai HuggingFace Spaces / Koyeb (chay lien tuc 1 container 24/7):
1. Tao Space moi tren HuggingFace chon SDK `Docker` (Blank), day `Dockerfile`, `README.md`, `cloud_keeper_standalone.cpp` len.
2. Vao `Settings -> Variables and secrets -> New secret`: dat `MW_BOT_POOL_JSON` = noi dung `mw_bot_pool.json`.
3. Container tu mo cong `7860` tra JSON trang thai giu phong va chay xuyen ngay dem.

Trien khai Termux Android / VPS Linux:
- `pkg install clang libcurl nlohmann-json` (hoac `apt install g++ libcurl4-openssl-dev nlohmann-json3-dev`)
- `g++ -std=c++17 -O2 cloud_keeper_standalone.cpp -o cloud_keeper -lcurl -pthread`
- Copy `mw_bot_pool.json` vao cung thu muc roi chay `./cloud_keeper`.
