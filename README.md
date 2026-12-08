# USB Client / Server — MFC C++ 編譯修正與排版版

**狀態：C++ 通訊核心已測試；Windows MFC 尚未編譯或實機驗收。不是正式發布版。**

## 本版修正（2026-12-08）
- Common/Core.cpp：以 #ifndef 保護 NOMINMAX 與 WIN32_LEAN_AND_MEAN，避免與專案巨集重複定義。
- Client/Client.cpp：補上 Shlobj.h；原 vcxproj 已連結 Shell32.lib。
- C++ 原始碼與標頭統一使用四空格、Allman 大括號、函式分行及 MFC Message Map 排版；提供 .clang-format。未變更功能或專案連結設定。
- 13 項核心測試及 1 項 Python/C++ 加密相容性測試重新通過；Windows MFC 編譯仍待實機驗證。

## Visual Studio 2022
安裝 Desktop development with C++、MSVC v143、Windows 10/11 SDK，以及 C++ MFC for latest v143 build tools (x86 & x64)。開啟 `USB_Client_Server_MFC.sln`，選 Release / x64，建置方案，或在 x64 Native Tools Command Prompt 執行 `build_release.bat`。輸出 `bin\Release\USB_Client.exe`、`USB_Server.exe`。使用動態 MFC，目標電腦需適用的 Visual C++ Redistributable x64。

## 安全測試（先不要改登錄檔）
1. 在專案目錄執行 `powershell -ExecutionPolicy Bypass -File .\setup_test_key.ps1`，建立隨機 `bin\Release\secret.txt`。跨電腦要以安全方式部署相同檔案，限制檔案 ACL，只允許授權管理者讀寫。不要使用舊的示範金鑰。
2. 執行 `bin\Release\USB_Server.exe`，預設只監聽 127.0.0.1:48999。跨電腦可改管理端 LAN IPv4 並啟動監聽；防火牆僅允許管理網段。
3. 執行 `bin\Release\USB_Client.exe /dryrun`。此模式不會寫 USBSTOR 登錄檔，使用獨立 `client-data-test` 資料夾，電腦名稱加 -TEST。
4. 檢查 Server 清單；插拔一支測試 USB 隨身碟，確認兩端時間、磁碟槽、卷標、檔案系統與事件類型。測試 USB 外接 SSD（UASP/橋接晶片可能報告不同 BusType）。
5. Server 選取 Client，推送新密碼並再次確認；Client 應提示更新。測試舊密碼無法解鎖、新密碼能模擬解鎖。預設初始密碼為 `Admin@1234`，立即變更。
6. 關閉 Server，拔插 USB；重啟 Server，確認事件補送。重啟 Client 確認密碼保留。測試 Server IP 改變及重新連線。
7. 在專用測試 Windows VM 或非生產電腦，先確認備份、管理員權限及 `restore_usb.bat` 可用。退出 dryrun，再以管理員執行 Client（沒有 `/dryrun` 即會嘗試在啟動時將 USBSTOR Start 設為 4）。驗證登錄值與實體 USB 儲存裝置使用情況；解鎖後驗證 Start=3。退出程式不會自動解鎖，這是沿用原版行為。
8. 緊急恢復：關閉 Client，以系統管理員執行 `restore_usb.bat`，必要時重插或重開機。

## 變更與限制
- 監控磁碟掛載/移除與基本資訊，不讀取檔案內容；USBSTOR 無法涵蓋所有 USB 儲存驅動、已掛載磁碟、鍵盤或滑鼠，非完整 DLP 或防繞過方案。
- 與原 Python 版維持 TCP 48999、換行 JSON、HELLO/WELCOME、USB_ARRIVAL/USB_REMOVAL、ADMIN_SET_PASSWORD 和簽章欄位順序。Python 版本需要設定相同金鑰。實際跨語言網路連線尚未驗收。
- 修正原版只在初次連線時送出暫存事件的問題；連線期間亦會送出新事件。沒有應用層 ACK；TCP send 成功不保證 Server 已儲存事件，故障時仍可能遺漏/重複。
- 密碼以 PBKDF2-HMAC-SHA256（200000 次、16-byte salt）保存。Windows 使用 CNG，Linux 測試使用 OpenSSL。HMAC 僅驗證密碼推送，不認證 HELLO 或 USB 事件，沒有 TLS 或防重放，不應暴露公網或直接投入正式 RCS 授權控制。Server GUI 依賴 Windows 使用者權限，不另設登入；保護安裝目錄及管理端帳號。
- 原版沒有 license 檔案授權產生器，本次不增加 RCS license 功能。
- Client 資料保存在 EXE 旁的 client-data 或 client-data-test 目錄，需要可寫權限。請限制其 ACL，避免本機非管理者修改密碼檔。

## 核心測試
Linux: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`（OpenSSL dev、CMake、C++17 編譯器）。Windows：使用 VS2022 命令提示字元，`cmake -S . -B build -A x64`、`cmake --build build --config Release`、`ctest --test-dir build -C Release --output-on-failure` 可測 Winsock/CNG 核心，仍須另外進行上述 MFC GUI/USB 實機驗收。
