/*

Mini Project 1 Submission
CS39006: Networks Laboratory - Spring 2025-26
ksocket.h

Group Details:
Member 1 Name: <Smriti>
Member 1 Roll number: <23CS30053>
Member 2 Name: <Sangeeta Kumari Mandal>
Member 2 Roll number: <23CS30047>
*/

#ifndef KSOCKET_H
#define KSOCKET_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/sem.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/time.h>
#include <stdint.h>

/* 
   Tunable parameters
  */
#define T           5
#define DROP_PROB   0.10f

/* 
   Protocol constants
   */
#define SOCK_KTP         100
#define MAX_KTP_SOCKETS  10
#define MSG_SIZE         512
#define RECV_BUF_SIZE    50
#define SEND_BUF_SIZE    50
#define WINDOW_SIZE      5

/* 
   Message types
   */
#define KTP_DATA     0
#define KTP_ACK      1
#define KTP_DUP_ACK  2

/*
   Custom errno values
   */
#define ENOSPACE    200
#define ENOTBOUND   201
#define ENOMESSAGE  202

/* 
   IPC keys
   */
#define SHM_KEY  0x4B545001
#define SEM_KEY  0x4B545002
#define SEM_GLOBAL    0
#define SEM_SOCKET(i) ((i) + 1)
#define SEM_COUNT     (MAX_KTP_SOCKETS + 1)

/* 
   Socket states
*/
#define SLOT_FREE     0
#define SLOT_REQSOCK  1
#define SLOT_READY    2
#define SLOT_INUSE    3
#define SLOT_CLOSING  4

/* 
   KTP header - uses 16-bit sequence numbers to avoid
   wrap-around issues (supports up to 65535 messages)
    */
typedef struct {
    uint8_t  type;       /* KTP_DATA | KTP_ACK | KTP_DUP_ACK */
    uint8_t  rwnd_size;  /* piggybacked receiver window size  */
    uint16_t seq_num;    /* 16-bit sequence number (1-65535)  */
} KTPHeader;

#define KTP_SEG_SIZE  ((int)(sizeof(KTPHeader) + MSG_SIZE))

/*
   Windows
   */
typedef struct {
    int      size;
    uint16_t seq_nums[10];  /* max WINDOW_SIZE=10 */
    int      count;
    struct   timeval last_sent_time;
} SenderWindow;

typedef struct {
    int      size;
    uint16_t seq_nums[50];  /* max RECV_BUF_SIZE=50 */
    int      count;
} ReceiverWindow;

/* 
   Message buffer slot
    */
typedef struct {
    int      is_valid;
    uint16_t seq_num;
    char     data[MSG_SIZE];
} MessageSlot;

/* 
   SM[i] - one KTP socket entry
 */
typedef struct {
    int    state;
    pid_t  pid;
    int    udp_sock_fd;

    struct sockaddr_in src_addr;
    struct sockaddr_in dst_addr;
    int    is_bound;
    int    bind_requested;

    /* Sender side */
    MessageSlot  send_buf[SEND_BUF_SIZE];
    int          send_buf_count;
    int          send_buf_start;
    uint16_t     next_seq_to_assign;   /* starts at 1 */
    SenderWindow swnd;

    /* Receiver side */
    MessageSlot    recv_buf[RECV_BUF_SIZE];
    int            recv_buf_count;
    int            recv_buf_start;
    uint16_t       last_inorder_seq;
    uint16_t       expected_seq;
    ReceiverWindow rwnd;
    int            nospace_flag;

    /* Out-of-order holding buffer (separate to avoid index collision) */
    MessageSlot ooo_buf[400];  /* enough for entire file */
} KTPSocket;

/* 
   Shared memory
  */
typedef struct {
    KTPSocket sockets[MAX_KTP_SOCKETS];
} SharedMemory;

/*
   Global error variable
*/
extern int ktp_errno;

/* 
   Semaphore helpers
    */
int  sem_lock(int semid, int sem_num);
int  sem_unlock(int semid, int sem_num);
int  get_semid(void);

SharedMemory *attach_shared_memory(void);

/* 
   Public API
    */
int k_socket(int domain, int type, int protocol);
int k_bind(int sockfd, struct sockaddr_in *src_addr,
           struct sockaddr_in *dst_addr);
int k_sendto(int sockfd, const void *buf, size_t len);
int k_recvfrom(int sockfd, void *buf, size_t len);
int k_close(int sockfd);
int dropMessage(float p);

#endif /* KSOCKET_H */
