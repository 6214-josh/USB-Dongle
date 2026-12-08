#include "../Common/Ui.h"
#include "resource.h"
#include <shellapi.h>
#include <Shlobj.h>
#include <winioctl.h>
#include <set>
class ClientDialog : public CDialogEx
{
    Inbox inbox;
    std::unique_ptr<usb::Client> client;
    std::filesystem::path dir;
    CListCtrl list;
    std::set<std::wstring> previous;
    std::string computer, ip;
    bool dry = false, initialized = false;
    int ticks = 0;
    bool isUsb(const std::wstring& root)
    {
        auto type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_REMOVABLE && type != DRIVE_FIXED)
            return false;
        std::wstring device = L"\\\\.\\" + root.substr(0, 2);
        HANDLE h = CreateFileW(device.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               0, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return type == DRIVE_REMOVABLE;
        STORAGE_PROPERTY_QUERY q{};
        q.PropertyId = StorageDeviceProperty;
        q.QueryType = PropertyStandardQuery;
        alignas(STORAGE_DEVICE_DESCRIPTOR) BYTE b[4096]{};
        DWORD n = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, b, sizeof b, &n, nullptr);
        CloseHandle(h);
        if (ok && n >= sizeof(STORAGE_DEVICE_DESCRIPTOR))
            return reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(b)->BusType == BusTypeUsb;
        return type == DRIVE_REMOVABLE;
    }

    std::set<std::wstring> snapshot()
    {
        std::set<std::wstring> s;
        DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; ++i)
            if (mask & (1u << i))
            {
                std::wstring root{wchar_t(L'A' + i), L':', L'\\'};
                if (isUsb(root))
                    s.insert(root);
            }
        return s;
    }

    void policy(bool enable)
    {
        if (dry)
        {
            SetDlgItemText(IDC_STATUS,
                           enable ? L"測試模式：模擬解除鎖定" : L"測試模式：模擬鎖定（未修改登錄檔）");
            return;
        }
        if (!IsUserAnAdmin())
        {
            SetDlgItemText(IDC_STATUS, L"需要系統管理員權限，未修改 USBSTOR");
            return;
        }
        HKEY h = nullptr;
        LONG e = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\USBSTOR", 0,
                               KEY_SET_VALUE | KEY_WOW64_64KEY, &h);
        if (e == ERROR_SUCCESS)
        {
            DWORD v = enable ? 3 : 4;
            e = RegSetValueExW(h, L"Start", 0, REG_DWORD, (const BYTE*)&v, sizeof v);
            RegCloseKey(h);
        }
        CString msg;
        if (e == ERROR_SUCCESS)
            msg = enable ? L"USBSTOR 已設啟用；必要時重新插拔或重開機"
                         : L"USBSTOR 已設停用；已掛載裝置可能仍可用";
        else
            msg.Format(L"USBSTOR 設定失敗，Windows error %ld", e);
        SetDlgItemText(IDC_STATUS, msg);
    }

    bool check()
    {
        if (!client)
            return true;
        std::string pw;
        if (!ask(this, L"請輸入本機解鎖密碼", pw))
            return false;
        if (client->check(pw))
            return true;
        AfxMessageBox(L"密碼不正確。", MB_ICONWARNING);
        return false;
    }

    void event(const std::wstring& root, bool arrival)
    {
        usb::Msg m{{"type", arrival ? "USB_ARRIVAL" : "USB_REMOVAL"},
                   {"ts", usb::now()},
                   {"drive", narrow(CString(root.substr(0, 2).c_str()))}};
        if (arrival)
        {
            wchar_t vol[261]{}, fs[261]{};
            if (GetVolumeInformationW(root.c_str(), vol, 261, nullptr, nullptr, nullptr, fs, 261))
            {
                m["volume_name"] = narrow(CString(vol));
                m["filesystem"] = narrow(CString(fs));
            }
        }
        insertRow(list, m, {"ts", "type", "drive", "volume_name", "filesystem"});
        try
        {
            client->enqueue(m);
        }
        catch (const std::exception& e)
        {
            SetDlgItemText(IDC_NET, L"事件儲存失敗：" + wide(e.what()));
        }
        if (arrival)
            MessageBeep(MB_ICONWARNING);
    }

public:
    ClientDialog() : CDialogEx(IDD_MAIN)
    {
    }

    BOOL OnInitDialog() override
    {
        CDialogEx::OnInitDialog();
        list.SubclassDlgItem(IDC_EVENTS, this);
        columns(list, {{L"時間", 150}, {L"事件", 125}, {L"磁碟槽", 65}, {L"卷標", 160}, {L"檔案系統", 105}});
        try
        {
            CString cmd = GetCommandLineW();
            dry = cmd.Find(L"/dryrun") >= 0;
            dir = exeDir() / (dry ? L"client-data-test" : L"client-data");
            computer = usb::hostname();
            if (dry)
                computer += "-TEST";
            ip = usb::localIps();
            auto key = sharedKey();
            client = std::make_unique<usb::Client>(dir, computer, ip, key,
                                                   [this](usb::Msg m) { inbox.add(std::move(m)); });
            std::string host = "127.0.0.1";
            if (std::filesystem::exists(dir / "client_config.json"))
            {
                auto m = usb::parse(usb::readFile(dir / "client_config.json"));
                if (!usb::get(m, "server_host").empty())
                    host = usb::get(m, "server_host");
            }
            SetDlgItemText(IDC_HOST, wide(host));
            SetDlgItemText(IDC_INFO, wide("Computer: " + computer + "   IP: " + ip));
            policy(false);
            previous = snapshot();
            client->start(host);
            initialized = true;
            SetTimer(1, 250, nullptr);
        }
        catch (const std::exception& e)
        {
            AfxMessageBox(L"初始化失敗：" + wide(e.what()), MB_ICONERROR);
            EndDialog(IDCANCEL);
        }
        return TRUE;
    }

    afx_msg void OnTimer(UINT_PTR id)
    {
        if (id != 1 || !initialized)
            return;
        for (auto& m : inbox.drain())
        {
            auto t = usb::get(m, "type");
            if (t == "CONNECTED")
                SetDlgItemText(IDC_NET, L"管理通道：已連線");
            else if (t == "DISCONNECTED")
                SetDlgItemText(IDC_NET, L"管理通道：未連線");
            else if (t == "PASSWORD_UPDATED")
                SetDlgItemText(IDC_STATUS, L"管理端已更新本機解鎖密碼");
            else if (t == "PASSWORD_REJECTED")
                SetDlgItemText(IDC_STATUS, L"拒絕密碼更新：簽章或格式錯誤");
        }
        if (++ticks % 4 == 0)
        {
            auto current = snapshot();
            for (auto& d : current)
                if (!previous.count(d))
                    event(d, true);
            for (auto& d : previous)
                if (!current.count(d))
                    event(d, false);
            previous = std::move(current);
        }
    }

    afx_msg void Save()
    {
        if (!client)
            return;
        CString h;
        GetDlgItemText(IDC_HOST, h);
        h.Trim();
        if (h.IsEmpty())
            h = L"127.0.0.1";
        try
        {
            usb::writeFile(dir / "client_config.json", usb::json({{"server_host", narrow(h)}}));
            client->start(narrow(h));
            SetDlgItemText(IDC_NET, L"重新連線中");
        }
        catch (const std::exception& e)
        {
            AfxMessageBox(wide(e.what()));
        }
    }

    afx_msg void Lock()
    {
        policy(false);
    }

    afx_msg void Unlock()
    {
        if (check())
            policy(true);
    }

    afx_msg void Quit()
    {
        OnCancel();
    }

    afx_msg void OnClose()
    {
        OnCancel();
    }

    void OnOK() override
    {
    }

    void OnCancel() override
    {
        if (initialized && !check())
            return;
        KillTimer(1);
        initialized = false;
        if (client)
            client->stop();
        CDialogEx::OnCancel();
    }

    DECLARE_MESSAGE_MAP()
};

BEGIN_MESSAGE_MAP(ClientDialog, CDialogEx)
    ON_WM_TIMER()
    ON_WM_CLOSE()
    ON_BN_CLICKED(IDC_SAVE, &ClientDialog::Save)
    ON_BN_CLICKED(IDC_LOCK, &ClientDialog::Lock)
    ON_BN_CLICKED(IDC_UNLOCK, &ClientDialog::Unlock)
    ON_BN_CLICKED(IDC_QUIT, &ClientDialog::Quit)
END_MESSAGE_MAP()

class ClientApp : public CWinApp
{
    BOOL InitInstance() override
    {
        INITCOMMONCONTROLSEX ic{sizeof ic, ICC_LISTVIEW_CLASSES};
        InitCommonControlsEx(&ic);
        CWinApp::InitInstance();
        ClientDialog dlg;
        m_pMainWnd = &dlg;
        dlg.DoModal();
        return FALSE;
    }
} app;
