#include "TCP.hpp"  // 包含自己的头文件
// 补充实现必需的头文件
#include <iostream>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <limits>
#include <chrono>
#include <signal.h>

using namespace std;  // C++标准命名空间（简化std::使用）

// ========== 全局变量定义（头文件里是声明，这里是定义） ==========
uint8_t TCP_recv_buf[RECV_BUF_LEN] = {0};
uint8_t TCP_recv_complete_flag = 0;
uint32_t TCP_recv_cur_len = 0;
int client_sock = -1;
struct sockaddr_in server_addr;
int capture_frame_count = 0;
double real_capture_fps = 0.0;

// PID工具全局变量定义
uint8_t TCP_recv_buf_pid[RECV_BUF_LEN] = {0};
uint8_t TCP_recv_complete_flag_pid = 0;
uint32_t TCP_recv_cur_len_pid = 0;
int client_sock_pid = -1;
struct sockaddr_in server_addr_pid;
PID_RECV_STATE pid_recv_state = PID_RECV_WAIT_LEN;
uint32_t pid_expect_data_len = 0;

// 日志防抖标志（静态，仅本文件可见）
static uint8_t pid_err_log_flag = 0;

// ========== 内部辅助函数（仅本文件使用，无需在头文件声明） ==========
static int TCP_init(void)
{
    client_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (client_sock < 0) 
    {
        cerr << "socket()失败：创建套接字出错！" << endl;
        return -1;
    }
    
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;                  
    server_addr.sin_port = htons(SERVER_PORT);         
    if (inet_pton(AF_INET, SERVER_IP, &server_addr.sin_addr) <= 0) 
    {
        cerr << "inet_pton()失败：IP地址格式错误！" << endl;
        close(client_sock);
        client_sock = -1;
        return -1;
    }
    return 1;
}

static int TCP_init_pid(void)
{
    client_sock_pid = socket(AF_INET, SOCK_STREAM, 0);
    if (client_sock_pid < 0) 
    {
        cerr << "socket_pid()失败：创建PID套接字出错！" << endl;
        return -1;
    }
    
    memset(&server_addr_pid, 0, sizeof(server_addr_pid));
    server_addr_pid.sin_family = AF_INET;                  
    server_addr_pid.sin_port = htons(SERVER_PORT_PID);    
    if (inet_pton(AF_INET, SERVER_IP, &server_addr_pid.sin_addr) <= 0) 
    {
        cerr << "inet_pton_pid()失败：IP地址格式错误！" << endl;
        close(client_sock_pid);
        client_sock_pid = -1;
        return -1;
    }
    return 1;
}

// ========== 对外公开函数实现 ==========
int connect_sever(void)
{
    TCP_init();
    cout << "向服务端发起TCP连接请求..." << endl;
    if (connect(client_sock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) 
    {
        cerr << "connect()失败：无法连接上位机，请检查IP/端口！" << endl;
        close(client_sock);
        client_sock = -1;
        return -1;
    }
    // 设置非阻塞模式
    int flags = fcntl(client_sock, F_GETFL, 0);
    fcntl(client_sock, F_SETFL, flags | O_NONBLOCK);

    cout << "已连接上位机，套接字已设为非阻塞模式" << endl;
    return 1;
}

int connect_sever_pid(void)
{
    TCP_init_pid();
    cout << "向PID工具服务端发起TCP连接请求..." << endl;
    if (connect(client_sock_pid, (struct sockaddr*)&server_addr_pid, sizeof(server_addr_pid)) < 0) 
    {
        cerr << "connect_pid()失败：无法连接PID上位机，请检查IP/端口！" << endl;
        close(client_sock_pid);
        client_sock_pid = -1;
        return -1;
    }
    // 设置非阻塞模式
    int flags = fcntl(client_sock_pid, F_GETFL, 0);
    fcntl(client_sock_pid, F_SETFL, flags | O_NONBLOCK);

    cout << "已连接PID上位机，套接字已设为非阻塞模式" << endl;
    return 1;
}

void end_connect(void)
{
    if (client_sock > 0) close(client_sock);
    if (client_sock_pid > 0) close(client_sock_pid);
}

int frame_upload(const cv::Mat &frame)
{
    if (frame.empty())
    {
        cerr << "图像为空，取消发送" << endl;
        return -1;
    }
    vector<uchar> jpeg_buf;
    vector<int> encode_params = {cv::IMWRITE_JPEG_QUALITY, JPEG_QUALITY};
    cv::imencode(".jpg", frame, jpeg_buf, encode_params);
    int data_len = jpeg_buf.size();

    // 发送数据长度
    int send_len = send(client_sock, &data_len, sizeof(int), 0);
    if (send_len <= 0) 
    {
        cerr << "send()失败：发送图像长度出错" << endl;
        return -1;
    }

    // 发送图像数据
    send_len = send(client_sock, jpeg_buf.data(), data_len, 0);
    if (send_len <= 0) 
    {
        cerr << "send()失败：发送图像数据出错" << endl;
        return -1;
    }
    return 1;
}

int send_image_raw(const uchar image[120][160])
{
    if (!image || client_sock <= 0)
    {
        return -1;
    }

    int data_len = 120 * 160;
    int data_len_net = htonl(data_len);

    if (send(client_sock, &data_len_net, sizeof(int), 0) <= 0)
    {
        return -1;
    }

    if (send(client_sock, (const void*)image, data_len, 0) <= 0)
    {
        return -1;
    }

    return 1;
}

int TCP_send(const uint8_t *buff, uint32_t length)
{
    uint32_t sent_total = 0;
    while (sent_total < length) {
        uint32_t remain = length - sent_total;
        ssize_t send_len = send(client_sock, buff + sent_total, remain, 0);
        
        if (send_len < 0) {
            if (errno == EINTR) continue;
            perror("send failed");
            return -1;
        }
        else if (send_len == 0) {
            fprintf(stderr, "connection closed\n");
            return -1;
        }

        sent_total += send_len;
    }
    return sent_total;
}

int TCP_send_pid(const uint8_t *buff, uint32_t length)
{
    uint32_t sent_total = 0;
    while (sent_total < length) {
        uint32_t remain = length - sent_total;
        ssize_t send_len = send(client_sock_pid, buff + sent_total, remain, 0);
        
        if (send_len < 0) {
            if (errno == EINTR) continue;
            perror("send_pid failed");
            return -1;
        }
        else if (send_len == 0) {
            fprintf(stderr, "pid connection closed\n");
            return -1;
        }

        sent_total += send_len;
    }
    return sent_total;
}

int TCP_receive(void)
{
    if (client_sock <= 0)
    {
        TCP_recv_complete_flag = 0;
        memset(TCP_recv_buf, 0, RECV_BUF_LEN);
        TCP_recv_cur_len = 0;
        return -1;
    }

    uint8_t temp_buf[128] = {0};
    ssize_t recv_len = recv(client_sock, temp_buf, sizeof(temp_buf), 0);
    if (recv_len > 0)
    {
        uint32_t free_buf_len = RECV_BUF_LEN - 1 - TCP_recv_cur_len;
        if (recv_len > free_buf_len)
        {
            recv_len = free_buf_len;
        }

        memcpy(&TCP_recv_buf[TCP_recv_cur_len], temp_buf, recv_len);
        TCP_recv_cur_len += recv_len;
        TCP_recv_buf[TCP_recv_cur_len] = '\0';
        TCP_recv_complete_flag = 1;

        return 1;
    }
    else if (recv_len == 0)
    {
        cerr << "上位机主动断开TCP连接！" << endl;
        close(client_sock);
        client_sock = -1;
        TCP_recv_complete_flag = 0;
        memset(TCP_recv_buf, 0, RECV_BUF_LEN);
        TCP_recv_cur_len = 0;
        return -1;
    }
    else
    {
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            return 0;
        }
        else
        {
            cerr << "TCP接收失败！错误码：" << errno << endl;
            close(client_sock);
            client_sock = -1;
            TCP_recv_complete_flag = 0;
            memset(TCP_recv_buf, 0, RECV_BUF_LEN);
            TCP_recv_cur_len = 0;
            return -1;
        }
    }
}

int TCP_receive_pid(void)
{
    if (client_sock_pid <= 0)
    {
        TCP_recv_complete_flag_pid = 0;
        memset(TCP_recv_buf_pid, 0, RECV_BUF_LEN);
        TCP_recv_cur_len_pid = 0;
        pid_recv_state = PID_RECV_WAIT_LEN;
        return -1;
    }

    uint8_t temp_buf[128] = {0};
    ssize_t recv_len = recv(client_sock_pid, temp_buf, sizeof(temp_buf), 0);
    
    // 非阻塞无数据：直接返回
    if (recv_len < 0)
    {
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            return 0;
        }
        else
        {
            cerr << "PID TCP接收失败！错误码：" << errno << endl;
            close(client_sock_pid);
            client_sock_pid = -1;
            TCP_recv_complete_flag_pid = 0;
            memset(TCP_recv_buf_pid, 0, RECV_BUF_LEN);
            TCP_recv_cur_len_pid = 0;
            pid_recv_state = PID_RECV_WAIT_LEN;
            return -1;
        }
    }
    
    // 对方关闭连接
    if (recv_len == 0)
    {
        cerr << "PID上位机主动断开TCP连接！" << endl;
        close(client_sock_pid);
        client_sock_pid = -1;
        TCP_recv_complete_flag_pid = 0;
        memset(TCP_recv_buf_pid, 0, RECV_BUF_LEN);
        TCP_recv_cur_len_pid = 0;
        pid_recv_state = PID_RECV_WAIT_LEN;
        return -1;
    }

    // 处理有效数据
    for (uint32_t i = 0; i < recv_len; i++)
    {
        if (pid_recv_state == PID_RECV_WAIT_LEN)
        {
            TCP_recv_buf_pid[TCP_recv_cur_len_pid++] = temp_buf[i];
            if (TCP_recv_cur_len_pid >= 4)
            {
                memcpy(&pid_expect_data_len, TCP_recv_buf_pid, 4);
                pid_expect_data_len = ntohl(pid_expect_data_len);
                
                // 防抖：无效长度只打印一次
                if (pid_expect_data_len == 0 || pid_expect_data_len > RECV_BUF_LEN)
                {
                    if (pid_err_log_flag == 0)
                    {
                        printf("⚠️ 无效PID长度：%d（仅提示一次）\n", pid_expect_data_len);
                        pid_err_log_flag = 1;
                    }
                    memset(TCP_recv_buf_pid, 0, RECV_BUF_LEN);
                    TCP_recv_cur_len_pid = 0;
                    pid_recv_state = PID_RECV_WAIT_LEN;
                    break;
                }
                
                // 有效长度：重置防抖标志
                pid_err_log_flag = 0;
                printf("✅ 准备接收PID数据，长度：%d字节\n", pid_expect_data_len);
                
                memset(TCP_recv_buf_pid, 0, RECV_BUF_LEN);
                TCP_recv_cur_len_pid = 0;
                pid_recv_state = PID_RECV_WAIT_DATA;
            }
        }
        else if (pid_recv_state == PID_RECV_WAIT_DATA)
        {
            if (TCP_recv_cur_len_pid < pid_expect_data_len)
            {
                TCP_recv_buf_pid[TCP_recv_cur_len_pid++] = temp_buf[i];
                if (TCP_recv_cur_len_pid == pid_expect_data_len)
                {
                    TCP_recv_complete_flag_pid = 1;
                    pid_recv_state = PID_RECV_WAIT_LEN;
                    printf("✅ PID数据接收完成，共%d字节\n", TCP_recv_cur_len_pid);
                }
            }
            else
            {
                memset(TCP_recv_buf_pid, 0, RECV_BUF_LEN);
                TCP_recv_cur_len_pid = 0;
                pid_recv_state = PID_RECV_WAIT_LEN;
                break;
            }
        }
    }
    return 1;
}

void TCP_clear_recv(void)
{
    memset(TCP_recv_buf, 0, RECV_BUF_LEN);
    TCP_recv_complete_flag = 0;
    TCP_recv_cur_len = 0;
}

void TCP_clear_recv_pid(void)
{
    memset(TCP_recv_buf_pid, 0, RECV_BUF_LEN);
    TCP_recv_complete_flag_pid = 0;
    TCP_recv_cur_len_pid = 0;
}
void receive_PID_parama(int &target_speed, float &p_l, float &i_l, float &d_l, float &p_r, float &i_r, float &d_r, float &camera_kp)
{
    string param_name;
    cout << "==============设置PID参数==============" << endl;
    cout << "当前参数值：" << endl;
    cout << "左轮PID: P=" << p_l << " I=" << i_l << " D=" << d_l << endl;
    cout << "右轮PID: P=" << p_r << " I=" << i_r << " D=" << d_r << endl;
    cout << "视觉KP: camera_KP=" << camera_kp << endl;  // 新增
    cout << "目标速度: " << target_speed << endl;
    cout << "======================================" << endl;
    
    while (true)
    {
        cout << "\n请输入要修改的参数名（输入q退出）：" << endl;
        cout << "可选参数：p_l, i_l, d_l, p_r, i_r, d_r, target_speed, camera_kp" << endl;  // 新增camera_kp
        cout << "输入：";
        
        cin.clear();
        cin >> param_name;

        if (param_name == "q" || param_name == "Q")
        {
            cout << "\n==============参数设定完成==============" << endl;
            printf("左轮PID: p_l=%f  i_l=%f  d_l=%f\n", p_l, i_l, d_l);
            printf("右轮PID: p_r=%f  i_r=%f  d_r=%f\n", p_r, i_r, d_r);
            printf("视觉KP: camera_kp=%f\n", camera_kp);  // 新增
            printf("目标速度: target_speed=%d\n", target_speed);
            cout << "======================================" << endl;
            return;
        }

        float float_val;
        int int_val;
        bool input_valid = true;

        if (param_name == "p_l")
        {
            cout << "请输入p_l的新值（当前值：" << p_l << "）：";
            cin >> float_val;
            p_l = float_val;
        }
        else if (param_name == "i_l")
        {
            cout << "请输入i_l的新值（当前值：" << i_l << "）：";
            cin >> float_val;
            i_l = float_val;
        }
        else if (param_name == "d_l")
        {
            cout << "请输入d_l的新值（当前值：" << d_l << "）：";
            cin >> float_val;
            d_l = float_val;
        }
        else if (param_name == "p_r")
        {
            cout << "请输入p_r的新值（当前值：" << p_r << "）：";
            cin >> float_val;
            p_r = float_val;
        }
        else if (param_name == "i_r")
        {
            cout << "请输入i_r的新值（当前值：" << i_r << "）：";
            cin >> float_val;
            i_r = float_val;
        }
        else if (param_name == "d_r")
        {
            cout << "请输入d_r的新值（当前值：" << d_r << "）：";
            cin >> float_val;
            d_r = float_val;
        }
        else if (param_name == "target_speed")
        {
            cout << "请输入target_speed的新值（当前值：" << target_speed << "）：";
            cin >> int_val;
            target_speed = int_val;
        }
        else if (param_name == "camera_kp")  // 新增camera_kp处理
        {
            cout << "请输入camera_kp的新值（当前值：" << camera_kp << "）：";
            cin >> float_val;
            camera_kp = float_val;
        }
        else
        {
            cout << "错误：输入的参数名无效！" << endl;
            input_valid = false;
        }

        if (input_valid && cin.fail())
        {
            cin.clear();
            cin.ignore(numeric_limits<streamsize>::max(), '\n');
            cout << "错误：输入的值不是有效的数字！" << endl;
        }
        else if (input_valid)
        {
            cout << "成功：参数" << param_name << "已更新！" << endl;
        }
    }
}

float float_ntohf(uint32_t float_big_endian) {
    uint32_t float_host_endian = ntohl(float_big_endian);
    float result;
    memcpy(&result, &float_host_endian, sizeof(float));
    return result;
}

void parse_pid_from_tool(int &target_speed, float &p_l, float &i_l, float &d_l, float &p_r, float &i_r, float &d_r, float &camera_kp)
{
    // 修改点3：长度判断从28→32
    if (TCP_recv_cur_len_pid != 32 || !TCP_recv_complete_flag_pid)
    {
        printf("❌ 数据长度错误（实际：%d，期望：32），跳过解析\n", TCP_recv_cur_len_pid);
        TCP_clear_recv_pid();
        return;
    }

    // 解析目标速度（4字节 int）
    int32_t target_speed_net;
    memcpy(&target_speed_net, TCP_recv_buf_pid, sizeof(int32_t));
    target_speed = (int)ntohl(target_speed_net);

    // 解析PID参数（每个float4字节，偏移量依次+4）
    uint32_t p_l_net, i_l_net, d_l_net, p_r_net, i_r_net, d_r_net, camera_kp_net;
    memcpy(&p_l_net,     TCP_recv_buf_pid + 4,  sizeof(uint32_t));  // 0-4: target_speed, 4-8: p_l
    memcpy(&i_l_net,     TCP_recv_buf_pid + 8,  sizeof(uint32_t));
    memcpy(&d_l_net,     TCP_recv_buf_pid + 12, sizeof(uint32_t));
    memcpy(&p_r_net,     TCP_recv_buf_pid + 16, sizeof(uint32_t));
    memcpy(&i_r_net,     TCP_recv_buf_pid + 20, sizeof(uint32_t));
    memcpy(&d_r_net,     TCP_recv_buf_pid + 24, sizeof(uint32_t));
    memcpy(&camera_kp_net, TCP_recv_buf_pid + 28, sizeof(uint32_t));  // 新增：camera_kp在28-32字节

    // 转换字节序
    p_l = float_ntohf(p_l_net);
    i_l = float_ntohf(i_l_net);
    d_l = float_ntohf(d_l_net);
    p_r = float_ntohf(p_r_net);
    i_r = float_ntohf(i_r_net);
    d_r = float_ntohf(d_r_net);
    camera_kp = float_ntohf(camera_kp_net);  // 新增：camera_kp转换

    // 打印解析结果（新增camera_kp）
    printf("✅ PID参数更新：目标速度=%d | 左P=%.2f 左I=%.2f 左D=%.4f | 右P=%.2f 右I=%.2f 右D=%.4f | 视觉KP=%.4f\n",
           target_speed, p_l, i_l, d_l, p_r, i_r, d_r, camera_kp);

    // 赋值给电机全局参数（保持原有逻辑，新增camera_kp赋值）
    Speed_P_l = p_l; 
    Speed_I_l = i_l; 
    Speed_P_r = p_r; 
    Speed_I_r = i_r; 

    //偏差kp
    //Kp_camera = camera_kp;  // 新增：赋值给视觉KP全局变量


    raw_target_gyro = camera_kp;  // 新增：赋值给视觉KP全局变量

    angular_Kp = d_l;
    angular_Kd = d_r;

    //微分
    // Speed_D_r = d_r;
    // Speed_D_l = d_l;

    // Speed_Goal_l = target_speed;
    // Speed_Goal_r = target_speed;

    //raw_target_gyro = target_speed;

    //基础速度
    base_speed = target_speed;

    TCP_clear_recv_pid();
}