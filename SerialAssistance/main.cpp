// #include "SerialPort.h"
// #include <iostream>
// #include <stdio.h>
// #include <stdlib.h>

// void myCallback(const char *data, int len)
// {
//     printf("收到 %d 字节: ", len);
//     printf("%s ", data);

//     printf("\n");
//     fflush(stdout);
// }

// int main()
// {
//     system("chcp 65001");   
//     SerialPort serial;

//     // 把回调函数地址告诉对象
//     serial.OnReceive = myCallback;

//     // 填写配置
//     SerialPort::Config cfg;
//     cfg.PortName = "COM3";
//     cfg.BaudRate = 115200;
//     cfg.DataBits = 8;
//     cfg.StopBits = 1;
//     cfg.Parity   = 0;

//     // 打开串口
//     if (!serial.Open(cfg)) {
//         printf("打开串口失败！\n");
//         printf("按回车退出\n");
//         getchar();
//         return 1;
//     }

//     printf("串口已打开，等待数据...\n");

//     // 发一条测试数据
//     const char *msg = "Hello Serial!";
//     serial.WriteByte(msg, 13);
//     printf("已发送: %s\n", msg);

//     // 停在这里等，后台线程有数据会自动调 myCallback
//     printf("按回车退出\n");
//     getchar();

//     serial.Close();
//     printf("已关闭\n");
//     return 0;
// }
