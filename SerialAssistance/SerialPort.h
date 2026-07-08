#ifndef SERIALPORT_H
#define SERIALPORT_H

#include <string>
#include <windows.h>

class SerialPort
{
public:

    friend DWORD WINAPI ThreadFunc(void* param);
    SerialPort();
    ~SerialPort();
    // 串口配置
    struct Config
    {
        // 串口名称
        std::string PortName;
        int BaudRate; // 波特率
        int DataBits; // 8位数据位
        int Parity;   // 0 = 无校验位，1 = 奇校验位，2 = 偶校验位
        int StopBits; // 1 = 1位停止位，2 = 2位停止位
    };

    bool Open(const Config &config); // 传入串口配置并打开串口
    bool Close();                    // 关闭唯一实例的串口，不需要传参
    bool IsOpen();
    bool WriteByte(const char *data, int len);

    void (*OnReceive)(const char *data, int len) = nullptr; // 接收数据回调函数指针



private:
    void ReadData();
    HANDLE handle = INVALID_HANDLE_VALUE; // 串口句柄，WINDOWS下使用HANDLE，需要用这个handle去操作串口
    void *threadHandle = nullptr;         // 线程句柄，需要用这个threadHandle去操作线程
  
    bool running = false;                 // 控制线程退出的开关
};

#endif
