/*
 * 验证用负载程序：由参数选择专用文件 I/O、loopback RST 或正常 FIN 场景。
 */
#define _GNU_SOURCE
/* 有界实机测试负载：只创建专用新文件或自己的loopback连接，不修改物理网络。 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
static volatile sig_atomic_t stopped;
// 收到退出信号时通知负载循环结束。
static void stop(int signal) { (void)signal; stopped=1; }
// 返回单调时钟秒值，用于限制负载时长。
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec+t.tv_nsec/1e9; }
// 在独占的新测试文件上生成限时同步 I/O，结束时删除此文件。
static int io_load(const char* path,double seconds) {
    // O_EXCL保证不覆盖用户文件。文件环形写入上限32MiB，结束只删除自己成功创建的文件。
    int fd=open(path,O_RDWR|O_CREAT|O_EXCL|O_DIRECT|O_DSYNC,0600);
    if(fd<0) { perror("exclusive direct IO file"); return 1; }
    void* buffer=NULL;
    if(posix_memalign(&buffer,4096,65536)) { close(fd); unlink(path); return 1; }
    memset(buffer,0xa5,65536);
    // bytes 累计写入量，offset 在固定大小的文件范围内循环。
    unsigned long long bytes=0; off_t offset=0;
    double end=now()+seconds;
    int result=0;
    while(!stopped && now()<end) {
        ssize_t count=pwrite(fd,buffer,65536,offset);
        if(count<0 && errno==EINTR) continue;
        if(count!=65536) { perror("direct write"); result=1; break; }
        bytes+=count; offset=(offset+count)%(32*1024*1024);
    }
    if(fsync(fd)) result=1;
    close(fd); free(buffer);
    if(unlink(path)) { perror("remove owned test file"); result=1; }
    printf("direct synchronous IO bytes=%llu; owned file removed\n",bytes);
    return result;
}
// 在 loopback 上生成限时短连接。reset 决定采用 RST 还是正常 FIN 关闭。
static int socket_load(int reset,double seconds) {
    int listener=socket(AF_INET,SOCK_STREAM,0);
    struct sockaddr_in address={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    if(listener<0 || bind(listener,(void*)&address,sizeof(address)) || listen(listener,1)) return 1;
    socklen_t length=sizeof(address);
    if(getsockname(listener,(void*)&address,&length)) return 1;
    unsigned int count=0;
    double end=now()+seconds;
    while(!stopped && now()<end) {
        int client=socket(AF_INET,SOCK_STREAM,0);
        if(client<0 || connect(client,(void*)&address,sizeof(address))) return 1;
        int accepted=accept(listener,NULL,NULL);
        if(accepted<0) return 1;
        if(reset) {
            struct linger linger={1,0};
            if(setsockopt(client,SOL_SOCKET,SO_LINGER,&linger,sizeof(linger))) return 1;
        } else shutdown(client,SHUT_WR);
        close(client);
        char byte;
        recv(accepted,&byte,1,0); // EOF或ECONNRESET，都是预期测试结果。
        close(accepted); count++;
        usleep(50000); // 约20个连接/秒，不做无界连接洪泛。
    }
    close(listener);
    printf("loopback %s connections=%u\n",reset ? "abortive RST" : "normal FIN",count);
    return 0;
}
// 解析负载类型和运行时长，分派给磁盘或 loopback 测试。
int main(int argc,char** argv) {
    signal(SIGINT,stop); signal(SIGTERM,stop); signal(SIGPIPE,SIG_IGN);
    if(argc<3) return 2;
    double seconds=strtod(argv[argc-1],NULL);
    if(seconds<=0 || seconds>30) return 2;
    if(!strcmp(argv[1],"io") && argc==4) return io_load(argv[2],seconds);
    if(!strcmp(argv[1],"rst") && argc==3) return socket_load(1,seconds);
    if(!strcmp(argv[1],"fin") && argc==3) return socket_load(0,seconds);
    return 2;
}
