#pragma once
#include <afxwin.h>
#include <afxcmn.h>
#include <afxdialogex.h>
#include <stdexcept>
#include <filesystem>
#include <mutex>
#include <vector>
#include "Core.h"
inline CString wide(const std::string& s)
{
    if (s.empty())
        return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    CString r;
    auto b = r.GetBuffer(n);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), b, n);
    r.ReleaseBuffer(n);
    return r;
}

inline std::string narrow(const CString& s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s, s.GetLength(), nullptr, 0, nullptr, nullptr);
    std::string r(n, '\0');
    if (n)
        WideCharToMultiByte(CP_UTF8, 0, s, s.GetLength(), r.data(), n, nullptr, nullptr);
    return r;
}

inline std::filesystem::path exeDir()
{
    wchar_t p[32768]{};
    auto n = GetModuleFileNameW(nullptr, p, 32768);
    if (!n || n == 32768)
        throw std::runtime_error("GetModuleFileName failed");
    return std::filesystem::path(p).parent_path();
}

inline std::string sharedKey()
{
    auto s = usb::readFile(exeDir() / "secret.txt");
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n'))
        s.pop_back();
    if (s.size() < 32 || s.size() > 1024)
        throw std::runtime_error("secret.txt must contain 32-1024 bytes; use the same key on both computers");
    return s;
}
struct Inbox
{
    std::mutex mu;
    std::vector<usb::Msg> msgs;
    void add(usb::Msg m)
    {
        std::lock_guard<std::mutex> l(mu);
        msgs.push_back(std::move(m));
    }

    std::vector<usb::Msg> drain()
    {
        std::lock_guard<std::mutex> l(mu);
        std::vector<usb::Msg> out;
        out.swap(msgs);
        return out;
    }
};

inline void columns(CListCtrl& list, const std::vector<std::pair<CString, int>>& c)
{
    list.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    int i = 0;
    for (auto& x : c)
        list.InsertColumn(i++, x.first, LVCFMT_LEFT, x.second);
}

inline void insertRow(CListCtrl& list, const usb::Msg& m, const std::vector<std::string>& keys)
{
    if (keys.empty())
        return;
    int row = list.InsertItem(0, wide(usb::get(m, keys[0])));
    for (size_t i = 1; i < keys.size(); ++i)
        list.SetItemText(row, (int)i, wide(usb::get(m, keys[i])));
    if (list.GetItemCount() > 5000)
        list.DeleteItem(list.GetItemCount() - 1);
}
// The same password prompt resource is built into each application.
class PasswordDialog : public CDialogEx
{
    CString title;

public:
    CString value;
    PasswordDialog(CWnd* parent, CString t) : CDialogEx(200, parent), title(t)
    {
    }

    BOOL OnInitDialog() override
    {
        CDialogEx::OnInitDialog();
        SetWindowText(title);
        return TRUE;
    }

    void OnOK() override
    {
        GetDlgItemText(201, value);
        CDialogEx::OnOK();
    }
};

inline bool ask(CWnd* parent, const CString& title, std::string& out)
{
    PasswordDialog d(parent, title);
    if (d.DoModal() != IDOK)
        return false;
    out = narrow(d.value);
    return true;
}
