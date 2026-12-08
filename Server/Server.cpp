#include "../Common/Ui.h"
#include "resource.h"
class ServerDialog : public CDialogEx
{
    Inbox inbox;
    std::unique_ptr<usb::Server> server;
    CListCtrl events;
    CListBox clients;
    std::vector<std::string> targets;
    bool listening = false;

public:
    ServerDialog() : CDialogEx(IDD_MAIN)
    {
    }

    BOOL OnInitDialog() override
    {
        CDialogEx::OnInitDialog();
        clients.SubclassDlgItem(IDC_CLIENTS, this);
        events.SubclassDlgItem(IDC_EVENTS, this);
        columns(events, {{L"時間", 150},
                         {L"電腦名稱", 125},
                         {L"Client IP", 120},
                         {L"事件", 125},
                         {L"磁碟槽", 65},
                         {L"卷標", 130},
                         {L"檔案系統", 100},
                         {L"連線來源", 140}});
        SetDlgItemText(IDC_BIND, L"127.0.0.1");
        try
        {
            server =
                std::make_unique<usb::Server>(sharedKey(), [this](usb::Msg m) { inbox.add(std::move(m)); });
            SetDlgItemText(IDC_INFO, wide("Local IP: " + usb::localIps() + " | TCP 48999"));
            Refresh();
            SetTimer(1, 200, nullptr);
            Start();
        }
        catch (const std::exception& e)
        {
            AfxMessageBox(L"初始化失敗：" + wide(e.what()), MB_ICONERROR);
            EndDialog(IDCANCEL);
        }
        return TRUE;
    }

    afx_msg void Start()
    {
        if (!server)
            return;
        CString bind;
        GetDlgItemText(IDC_BIND, bind);
        bind.Trim();
        if (bind == L"0.0.0.0" &&
            AfxMessageBox(L"開放所有網路介面。請僅在受信任的管理網路使用，並限制防火牆來源。確定？",
                          MB_YESNO | MB_ICONWARNING) != IDYES)
            return;
        try
        {
            server->start(narrow(bind));
            listening = true;
            SetDlgItemText(IDC_INFO, L"監聽：" + bind + L":48999 | Local IP: " + wide(usb::localIps()));
            Refresh();
        }
        catch (const std::exception& e)
        {
            listening = false;
            SetDlgItemText(IDC_INFO, L"監聽失敗");
            AfxMessageBox(wide(e.what()), MB_ICONERROR);
            Refresh();
        }
    }

    afx_msg void Refresh()
    {
        if (!server)
            return;
        std::string selected;
        int n = clients.GetCurSel();
        if (n >= 0 && size_t(n) < targets.size())
            selected = targets[n];
        clients.ResetContent();
        targets = {"*"};
        clients.AddString(L"ALL (*)");
        for (auto& m : server->clients())
        {
            auto name = usb::get(m, "computer");
            targets.push_back(name);
            clients.AddString(wide(name + " [" + usb::get(m, "client_ip") + "]"));
        }
        for (size_t i = 0; i < targets.size(); ++i)
            if (targets[i] == selected)
                clients.SetCurSel((int)i);
    }

    afx_msg void Push()
    {
        int n = clients.GetCurSel();
        if (!listening || n < 0 || size_t(n) >= targets.size())
        {
            AfxMessageBox(L"請先選擇 ALL 或一台 Client。");
            return;
        }
        auto target = targets[n];
        std::string pw, confirm;
        if (!ask(this, L"設定新解鎖密碼", pw) || pw.empty() || !ask(this, L"再次輸入新密碼", confirm))
            return;
        if (pw != confirm)
        {
            AfxMessageBox(L"兩次密碼不一致。", MB_ICONWARNING);
            return;
        }
        try
        {
            int count = server->push(target, pw);
            CString s;
            s.Format(L"已送出給 %d 台 Client（送出不等於 Client 已套用，請在 Client 確認）。", count);
            AfxMessageBox(s);
        }
        catch (const std::exception& e)
        {
            AfxMessageBox(wide(e.what()));
        }
    }

    afx_msg void OnTimer(UINT_PTR id)
    {
        if (id != 1)
            return;
        bool refresh = false;
        for (auto& m : inbox.drain())
        {
            if (usb::get(m, "type") == "CLIENTS_CHANGED")
                refresh = true;
            else
                insertRow(
                    events, m,
                    {"ts", "computer", "client_ip", "type", "drive", "volume_name", "filesystem", "peer"});
        }
        if (refresh)
            Refresh();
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
        KillTimer(1);
        if (server)
            server->stop();
        CDialogEx::OnCancel();
    }

    DECLARE_MESSAGE_MAP()
};

BEGIN_MESSAGE_MAP(ServerDialog, CDialogEx)
    ON_WM_TIMER()
    ON_WM_CLOSE()
    ON_BN_CLICKED(IDC_START, &ServerDialog::Start)
    ON_BN_CLICKED(IDC_REFRESH, &ServerDialog::Refresh)
    ON_BN_CLICKED(IDC_PUSH, &ServerDialog::Push)
END_MESSAGE_MAP()

class ServerApp : public CWinApp
{
    BOOL InitInstance() override
    {
        INITCOMMONCONTROLSEX ic{sizeof ic, ICC_LISTVIEW_CLASSES};
        InitCommonControlsEx(&ic);
        CWinApp::InitInstance();
        ServerDialog dlg;
        m_pMainWnd = &dlg;
        dlg.DoModal();
        return FALSE;
    }
} app;
