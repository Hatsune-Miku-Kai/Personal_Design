#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <string>
#include <algorithm>
#include "MainWindow.h"
#include "SerialPort.h"

// ========== 自定义消息 ==========
// 串口收到数据时，读线程通过 PostMessage 发这个消息给主窗口
// 主窗口在主线程中安全地更新界面
#define WM_SERIAL_DATA (WM_APP + 1)

// 用来跨线程传递串口数据的结构体
struct SerialData {
    char data[4096];
    int len;
};

// ========== 全局变量 ==========
SerialPort g_serial;           // 串口对象
HWND g_hWnd;                   // 主窗口句柄
unsigned long g_rxCount = 0;   // 接收字节计数
unsigned long g_txCount = 0;   // 发送字节计数

// ========== 扫描当前电脑可用的串口 ==========
// 读注册表 HKEY_LOCAL_MACHINE\HARDWARE\DEVICEMAP\SERIALCOMM
// 返回所有可用串口名，按端口号数字排序
std::vector<std::string> EnumSerialPorts()
{
    std::vector<std::string> ports;

    HKEY hKey;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return ports;  // 打不开就返回空列表
    }

    DWORD index = 0;
    char valueName[256];
    DWORD valueNameSize;
    char valueData[256];
    DWORD valueDataSize;
    DWORD type;

    while (true) {
        valueNameSize = sizeof(valueName);
        valueDataSize = sizeof(valueData);

        if (RegEnumValueA(hKey, index, valueName, &valueNameSize,
                          NULL, &type, (LPBYTE)valueData, &valueDataSize) != ERROR_SUCCESS) {
            break;
        }
        ports.push_back(valueData);
        index++;
    }

    RegCloseKey(hKey);

    // 按端口号数字排序（否则 COM10 会排在 COM2 前面）
    std::sort(ports.begin(), ports.end(), [](const std::string& a, const std::string& b) {
        int numA = atoi(a.c_str() + 3);  // 跳过 "COM" 取数字
        int numB = atoi(b.c_str() + 3);
        return numA < numB;
    });

    return ports;
}

// 刷新端口下拉框（清空旧列表，重新扫描填充）
void RefreshPortComboBox(HWND hWnd)
{
    HWND hPort = GetDlgItem(hWnd, IDC_PORT_COMBO);

    // 记住当前选中的串口（如果有）
    char oldSelection[64] = "";
    int sel = SendMessage(hPort, CB_GETCURSEL, 0, 0);
    if (sel >= 0) {
        SendMessage(hPort, CB_GETLBTEXT, sel, (LPARAM)oldSelection);
    }

    // 清空旧列表
    SendMessage(hPort, CB_RESETCONTENT, 0, 0);

    // 重新扫描并填充
    std::vector<std::string> ports = EnumSerialPorts();
    int selectIndex = 0;
    for (int i = 0; i < (int)ports.size(); i++) {
        SendMessage(hPort, CB_ADDSTRING, 0, (LPARAM)ports[i].c_str());

        // 如果之前选的串口还在，保持选中
        if (ports[i] == oldSelection) {
            selectIndex = i;
        }
    }

    // 选中
    if (!ports.empty()) {
        SendMessage(hPort, CB_SETCURSEL, selectIndex, 0);
    }
}

// ========== 辅助函数 ==========

// 把一个十六进制字符转成数值
// '0'-'9' -> 0-9, 'A'-'F' -> 10-15, 'a'-'f' -> 10-15
int hexCharToValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;  // 非法字符
}

// 把 Hex 字符串转成字节数组（发送用）
// "48 65 6C" -> {0x48, 0x65, 0x6C}
// 返回字节数
int hexStringToBytes(const char* hexStr, unsigned char* out, int maxOut)
{
    int count = 0;
    int i = 0;

    while (hexStr[i] != '\0' && count < maxOut) {
        // 跳过空格和逗号
        while (hexStr[i] == ' ' || hexStr[i] == ',') i++;
        if (hexStr[i] == '\0') break;

        // 取高位
        int high = hexCharToValue(hexStr[i]);
        if (high < 0) { i++; continue; }
        i++;

        // 取低位
        int low = 0;
        if (hexStr[i] != '\0' && hexStr[i] != ' ' && hexStr[i] != ',') {
            low = hexCharToValue(hexStr[i]);
            if (low < 0) low = 0;
            i++;
        }

        out[count++] = (unsigned char)(high * 16 + low);
    }
    return count;
}

// 把字节数组转成 Hex 字符串（显示用）
// {0x48, 0x65} -> "48 65 "
void bytesToHexString(const char* data, int len, char* out)
{
    const char* hexTable = "0123456789ABCDEF";
    int pos = 0;
    for (int i = 0; i < len; i++) {
        out[pos++] = hexTable[(unsigned char)data[i] >> 4];
        out[pos++] = hexTable[(unsigned char)data[i] & 0x0F];
        out[pos++] = ' ';
    }
    out[pos] = '\0';
}

// 往 EDIT 控件末尾追加文本
void AppendText(HWND hEdit, const char* text)
{
    int len = GetWindowTextLength(hEdit);
    SendMessage(hEdit, EM_SETSEL, len, len);
    SendMessage(hEdit, EM_REPLACESEL, 0, (LPARAM)text);
}

// 更新 TX/RX 字节统计显示
void UpdateCounters(HWND hWnd)
{
    char buf[64];
    sprintf(buf, "TX: %lu  RX: %lu", g_txCount, g_rxCount);
    SetDlgItemText(hWnd, IDC_STATUS_LABEL, buf);
}

// ========== 串口数据回调 ==========
// 这个函数在【读线程】中被调用，不能直接操作界面控件
// 用 PostMessage 把数据发给主窗口，主窗口在主线程中更新界面
void OnSerialData(const char* data, int len)
{
    // new 一块内存存数据，主线程收到消息后 delete
    SerialData* sd = new SerialData();
    memcpy(sd->data, data, len);
    sd->len = len;

    // 发消息给主窗口，不等待（PostMessage 是异步的）
    PostMessageA(g_hWnd, WM_SERIAL_DATA, 0, (LPARAM)sd);
}

// ========== 窗口过程函数 ==========
LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    // ========================================
    // WM_CREATE: 窗口刚创建，在这里摆控件
    // ========================================
    case WM_CREATE:
    {
        // ---- 标签 ----
        CreateWindowEx(0, "STATIC", "端口:",
            WS_CHILD | WS_VISIBLE, 10, 13, 35, 20, hWnd, NULL, NULL, NULL);
        CreateWindowEx(0, "STATIC", "波特率:",
            WS_CHILD | WS_VISIBLE, 125, 13, 45, 20, hWnd, NULL, NULL, NULL);
        CreateWindowEx(0, "STATIC", "数据位:",
            WS_CHILD | WS_VISIBLE, 250, 13, 45, 20, hWnd, NULL, NULL, NULL);
        CreateWindowEx(0, "STATIC", "停止位:",
            WS_CHILD | WS_VISIBLE, 355, 13, 45, 20, hWnd, NULL, NULL, NULL);
        CreateWindowEx(0, "STATIC", "校验位:",
            WS_CHILD | WS_VISIBLE, 460, 13, 45, 20, hWnd, NULL, NULL, NULL);

        // ---- 下拉框 ----
        CreateWindowEx(0, "COMBOBOX", NULL,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            45, 10, 70, 200, hWnd, (HMENU)IDC_PORT_COMBO, NULL, NULL);
        CreateWindowEx(0, "COMBOBOX", NULL,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            170, 10, 70, 200, hWnd, (HMENU)IDC_BAUD_COMBO, NULL, NULL);
        CreateWindowEx(0, "COMBOBOX", NULL,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            295, 10, 50, 200, hWnd, (HMENU)IDC_DATABITS_COMBO, NULL, NULL);
        CreateWindowEx(0, "COMBOBOX", NULL,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            400, 10, 50, 200, hWnd, (HMENU)IDC_STOPBITS_COMBO, NULL, NULL);
        CreateWindowEx(0, "COMBOBOX", NULL,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            505, 10, 70, 200, hWnd, (HMENU)IDC_PARITY_COMBO, NULL, NULL);

        // ---- 按钮 ----
        CreateWindowEx(0, "BUTTON", "打开串口",
            WS_CHILD | WS_VISIBLE, 10, 45, 90, 30, hWnd, (HMENU)IDC_OPEN_BTN, NULL, NULL);
        CreateWindowEx(0, "BUTTON", "清空接收",
            WS_CHILD | WS_VISIBLE, 110, 45, 90, 30, hWnd, (HMENU)IDC_CLEAR_BTN, NULL, NULL);

        // ---- 复选框 ----
        CreateWindowEx(0, "BUTTON", "Hex显示",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 210, 48, 80, 25, hWnd, (HMENU)IDC_HEX_RECV_CHECK, NULL, NULL);
        CreateWindowEx(0, "BUTTON", "Hex发送",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 300, 48, 80, 25, hWnd, (HMENU)IDC_HEX_SEND_CHECK, NULL, NULL);

        // ---- 状态标签 ----
        CreateWindowEx(0, "STATIC", "TX: 0  RX: 0",
            WS_CHILD | WS_VISIBLE, 400, 50, 150, 20, hWnd, (HMENU)IDC_STATUS_LABEL, NULL, NULL);

        // ---- 接收区 ----
        CreateWindowEx(0, "STATIC", "接收区:",
            WS_CHILD | WS_VISIBLE, 10, 85, 60, 20, hWnd, NULL, NULL, NULL);
        CreateWindowEx(0, "EDIT", NULL,
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
            10, 105, 780, 250, hWnd, (HMENU)IDC_RECEIVE_EDIT, NULL, NULL);

        // ---- 发送区 ----
        CreateWindowEx(0, "STATIC", "发送区:",
            WS_CHILD | WS_VISIBLE, 10, 375, 60, 20, hWnd, NULL, NULL, NULL);
        CreateWindowEx(0, "EDIT", "",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            10, 400, 680, 30, hWnd, (HMENU)IDC_SEND_EDIT, NULL, NULL);
        CreateWindowEx(0, "BUTTON", "发送",
            WS_CHILD | WS_VISIBLE, 700, 400, 80, 30, hWnd, (HMENU)IDC_SEND_BTN, NULL, NULL);

        // ---- 给下拉框填充选项 ----
        // 端口（自动扫描当前电脑可用串口）
        RefreshPortComboBox(hWnd);

        // 波特率
        HWND hBaud = GetDlgItem(hWnd, IDC_BAUD_COMBO);
        const char* bauds[] = {"9600", "19200", "38400", "57600", "115200"};
        for (int i = 0; i < 5; i++)
            SendMessage(hBaud, CB_ADDSTRING, 0, (LPARAM)bauds[i]);
        SendMessage(hBaud, CB_SETCURSEL, 4, 0);  // 默认 115200

        // 数据位
        HWND hData = GetDlgItem(hWnd, IDC_DATABITS_COMBO);
        SendMessage(hData, CB_ADDSTRING, 0, (LPARAM)"8");
        SendMessage(hData, CB_ADDSTRING, 0, (LPARAM)"7");
        SendMessage(hData, CB_ADDSTRING, 0, (LPARAM)"6");
        SendMessage(hData, CB_ADDSTRING, 0, (LPARAM)"5");
        SendMessage(hData, CB_SETCURSEL, 0, 0);

        // 停止位
        HWND hStop = GetDlgItem(hWnd, IDC_STOPBITS_COMBO);
        SendMessage(hStop, CB_ADDSTRING, 0, (LPARAM)"1");
        SendMessage(hStop, CB_ADDSTRING, 0, (LPARAM)"2");
        SendMessage(hStop, CB_SETCURSEL, 0, 0);

        // 校验位
        HWND hParity = GetDlgItem(hWnd, IDC_PARITY_COMBO);
        SendMessage(hParity, CB_ADDSTRING, 0, (LPARAM)"无");
        SendMessage(hParity, CB_ADDSTRING, 0, (LPARAM)"奇校验");
        SendMessage(hParity, CB_ADDSTRING, 0, (LPARAM)"偶校验");
        SendMessage(hParity, CB_SETCURSEL, 0, 0);

        // 增大接收区文本框的最大长度（默认约32KB，改成1MB）
        HWND hRecv = GetDlgItem(hWnd, IDC_RECEIVE_EDIT);
        SendMessage(hRecv, EM_LIMITTEXT, 1024 * 1024, 0);
    }
    break;

    // ========================================
    // WM_COMMAND: 用户点了按钮或改了下拉框
    // ========================================
    case WM_COMMAND:
    {
        int controlId = LOWORD(wParam);   // 哪个控件
        int notifyCode = HIWORD(wParam);  // 什么操作

        // 端口下拉框被打开时，自动刷新串口列表
        // （这样插拔 USB 串口后，重新打开下拉框就能看到新串口）
        if (controlId == IDC_PORT_COMBO && notifyCode == CBN_DROPDOWN)
        {
            // 串口打开时不刷新（避免正在使用时列表变动）
            if (!g_serial.IsOpen()) {
                RefreshPortComboBox(hWnd);
            }
        }

        if (notifyCode == BN_CLICKED)  // 按钮被点击
        {
            switch (controlId)
            {
            // ---- 打开/关闭串口 ----
            case IDC_OPEN_BTN:
            {
                if (g_serial.IsOpen())
                {
                    // 串口已打开，点击就是关闭
                    g_serial.Close();
                    SetDlgItemText(hWnd, IDC_OPEN_BTN, "打开串口");
                }
                else
                {
                    // 串口未打开，点击就是打开
                    // 读取下拉框的值
                    SerialPort::Config cfg;
                    char buf[64];

                    GetDlgItemText(hWnd, IDC_PORT_COMBO, buf, sizeof(buf));
                    cfg.PortName = buf;

                    GetDlgItemText(hWnd, IDC_BAUD_COMBO, buf, sizeof(buf));
                    cfg.BaudRate = atoi(buf);

                    GetDlgItemText(hWnd, IDC_DATABITS_COMBO, buf, sizeof(buf));
                    cfg.DataBits = atoi(buf);

                    // 停止位：选 "1" 对应 1，选 "2" 对应 2
                    int stopIdx = SendDlgItemMessage(hWnd, IDC_STOPBITS_COMBO, CB_GETCURSEL, 0, 0);
                    cfg.StopBits = (stopIdx == 0) ? 1 : 2;

                    // 校验位：0=无, 1=奇, 2=偶
                    int parityIdx = SendDlgItemMessage(hWnd, IDC_PARITY_COMBO, CB_GETCURSEL, 0, 0);
                    cfg.Parity = parityIdx;

                    // 设置回调
                    g_serial.OnReceive = OnSerialData;

                    // 打开串口
                    if (g_serial.Open(cfg)) {
                        SetDlgItemText(hWnd, IDC_OPEN_BTN, "关闭串口");
                    } else {
                        MessageBox(hWnd, "打开串口失败！\n端口可能不存在或被占用。", "错误", MB_OK | MB_ICONERROR);
                    }
                }
            }
            break;

            // ---- 发送数据 ----
            case IDC_SEND_BTN:
            {
                if (!g_serial.IsOpen()) {
                    MessageBox(hWnd, "请先打开串口", "提示", MB_OK);
                    break;
                }

                // 读取发送框内容
                char sendBuf[4096];
                GetDlgItemText(hWnd, IDC_SEND_EDIT, sendBuf, sizeof(sendBuf));

                if (strlen(sendBuf) == 0) break;

                // 检查是否勾选了 Hex 发送
                int isHexSend = SendDlgItemMessage(hWnd, IDC_HEX_SEND_CHECK, BM_GETCHECK, 0, 0);

                if (isHexSend == BST_CHECKED) {
                    // Hex 模式：把 "48 65 6C" 转成字节发送
                    unsigned char bytes[4096];
                    int len = hexStringToBytes(sendBuf, bytes, 4096);
                    if (len > 0) {
                        g_serial.WriteByte((const char*)bytes, len);
                        g_txCount += len;
                    }
                } else {
                    // ASCII 模式：直接发送文本
                    int len = strlen(sendBuf);
                    g_serial.WriteByte(sendBuf, len);
                    g_txCount += len;
                }

                UpdateCounters(hWnd);
            }
            break;

            // ---- 清空接收 ----
            case IDC_CLEAR_BTN:
            {
                SetDlgItemText(hWnd, IDC_RECEIVE_EDIT, "");
                g_rxCount = 0;
                g_txCount = 0;
                UpdateCounters(hWnd);
            }
            break;
            }
        }
    }
    break;

    // ========================================
    // WM_SERIAL_DATA: 收到串口数据（自定义消息）
    // 这里在主线程中，可以安全操作界面
    // ========================================
    case WM_SERIAL_DATA:
    {
        SerialData* sd = (SerialData*)lParam;

        HWND hRecv = GetDlgItem(hWnd, IDC_RECEIVE_EDIT);

        // 检查是否勾选了 Hex 显示
        int isHexRecv = SendDlgItemMessage(hWnd, IDC_HEX_RECV_CHECK, BM_GETCHECK, 0, 0);

        if (isHexRecv == BST_CHECKED) {
            // Hex 模式显示
            char hexStr[12300];  // 4096 * 3 + 余量
            bytesToHexString(sd->data, sd->len, hexStr);
            strcat(hexStr, "\r\n");  // 换行
            AppendText(hRecv, hexStr);
        } else {
            // ASCII 模式显示
            char display[4100];
            memcpy(display, sd->data, sd->len);
            display[sd->len] = '\0';
            strcat(display, "\r\n");
            AppendText(hRecv, display);
        }

        // 更新接收字节计数
        g_rxCount += sd->len;
        UpdateCounters(hWnd);

        // 释放内存（回调函数里 new 的，这里 delete）
        delete sd;
    }
    break;

    // ========================================
    // WM_DESTROY: 窗口被关闭
    // ========================================
    case WM_DESTROY:
        g_serial.Close();   // 确保串口关闭
        PostQuitMessage(0);
        break;

    default:
        return DefWindowProc(hWnd, msg, wParam, lParam);
    }
    return 0;
}

// ========== 程序入口 ==========
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    const char* className = "SerialAssistantClass";

    // 注册窗口类
    WNDCLASSEX wc = {0};
    wc.cbSize = sizeof(WNDCLASSEX);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = className;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassEx(&wc);

    // 创建窗口
    g_hWnd = CreateWindowEx(
        0, className, "串口助手",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        820, 500,
        NULL, NULL, hInstance, NULL);

    ShowWindow(g_hWnd, nCmdShow);
    UpdateWindow(g_hWnd);

    // 消息循环
    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0))
    {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    return (int)msg.wParam;
}
