#include <chrono>
#include <windows.h>

#include "SerialPort.h"

SerialPort::SerialPort()
{
}
SerialPort::~SerialPort()
{
    Close(); // 关闭串口时，调用Close方法关闭串口资源
}

bool SerialPort::IsOpen()
{
    return handle != INVALID_HANDLE_VALUE; // 如果handle不是INVALID_HANDLE_VALUE，说明串口已打开
}

bool SerialPort::WriteByte(const char *data, int len)
{
    if (!IsOpen()) // 如果串口未打开，返回false
    {
        return false;
    }
    unsigned long bytesWritten = 0;                              // windows告诉你实际写入的字节数
    return WriteFile(handle, data, len, &bytesWritten, nullptr); // 写入数据到串口
}

void SerialPort::ReadData()
{
    char buf[4096];
    DWORD got;

    while (running)
    {
        if (ReadFile(handle, buf, 4096, &got, NULL) && got > 0)
        {
            buf[got] = '\0';
            if (OnReceive)
            {
                OnReceive(buf, got);
            }
        }
        else
        {
            Sleep(1);
        }
    }
}

DWORD WINAPI ThreadFunc(void *param)
{
    ((SerialPort *)param)->ReadData();
    return 0;
}

bool SerialPort::Open(const Config &config)
{
    // 第1步：打开串口
    std::string path = "\\\\.\\" + config.PortName;
    handle = CreateFileA(             // 用我们的串口类中管理的handle接收打开串口的句柄
        path.c_str(),                 // 串口的路径
        GENERIC_READ | GENERIC_WRITE, // 配置可读写
        0, NULL, OPEN_EXISTING, 0, NULL);
    /*
        handle = CreateFileA(
        path.c_str(),                 // 1. 设备路径
        GENERIC_READ | GENERIC_WRITE, // 2. 访问权限，同时开启读、写权限，满足串口收发数据需求。
        0,                            // 3. 共享模式，0代表独占模式：当前程序占用串口后，其他进程 / 程序无法再打开该串口
        NULL,                         // 4. 安全属性，null表示系统默认安全配置
        OPEN_EXISTING,                // 5. 打开方式，仅打开已存在的设备；串口不存在 / 被占用时，函数直接打开失败
        0,                            // 6. 标志与属性，0表示无特殊标志与属性，未开启特殊标记，默认同步 I/O
        NULL                          // 7. 模板文件句柄
    );
    */

    if (handle == INVALID_HANDLE_VALUE)
    {
        return false;
    }

    // 第2步：配置串口参数
    DCB dcb = {0};
    dcb.DCBlength = sizeof(DCB);
    GetCommState(handle, &dcb); // 获取当前串口参数
    dcb.BaudRate = config.BaudRate;
    dcb.ByteSize = config.DataBits;
    dcb.Parity = config.Parity;
    dcb.StopBits = config.StopBits;
    dcb.fBinary = TRUE;
    SetCommState(handle, &dcb); // 设置串口参数

    // 第3步：设置超时
    COMMTIMEOUTS to = {0};
    to.ReadIntervalTimeout = MAXDWORD;
    SetCommTimeouts(handle, &to);

    // 第4步：启动读线程
    running = true;
    DWORD tid;
    threadHandle = CreateThread(NULL, 0, ThreadFunc, this, 0, &tid);

    /*
        HANDLE CreateThread(
        LPSECURITY_ATTRIBUTES lpThreadAttributes,  // 安全属性，null使用默认设置，句柄不被子进程继承。
        SIZE_T                dwStackSize,         // 栈大小，填 0 使用系统默认栈大小。
        LPTHREAD_START_ROUTINE lpStartAddress,     // 线程入口函数，必须是DWORD WINAPI 函数
        LPVOID                lpParameter,        // 传给线程的参数，在本实例中，是将参数传给了ThreadFunc函数，this指向的是SerialPort类的实例
        DWORD                 dwCreationFlags,    // 创建标志，0 = 创建后立即运行线程
        LPDWORD               lpThreadId          // 输出线程ID
    );*/

    return true;
}

bool SerialPort::Close()
{
    running = false;
    if (threadHandle)
    {
        WaitForSingleObject(threadHandle, 2000);
        CloseHandle(threadHandle);
        threadHandle = nullptr;
    }
    if (handle != INVALID_HANDLE_VALUE)
    {
        CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
    return true;
}

