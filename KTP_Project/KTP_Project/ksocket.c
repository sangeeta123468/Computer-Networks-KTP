/*

Mini Project 1 Submission - ksocket.c
CS39006: Networks Laboratory - Spring 2025-26
Group Details:
Member 1 Name: <Smriti>
Member 1 Roll number: <23CS30053>
Member 2 Name: <Sangeeta Kumari Mandal>
Member 2 Roll number: <23CS30047>
*/
#include "ksocket.h"

int ktp_errno = 0;

int dropMessage(float p) {
    return ((float)rand() / (float)RAND_MAX) < p ? 1 : 0;
}

int get_semid(void) {
    int semid = semget(SEM_KEY, 0, 0666);
    if (semid < 0) perror("semget (attach sem)");
    return semid;
}

int sem_lock(int semid, int sem_num) {
    struct sembuf op = { (short)sem_num, -1, 0 };
    while (semop(semid, &op, 1) < 0)
        if (errno != EINTR) { perror("semop lock"); return -1; }
    return 0;
}

int sem_unlock(int semid, int sem_num) {
    struct sembuf op = { (short)sem_num, 1, 0 };
    while (semop(semid, &op, 1) < 0)
        if (errno != EINTR) { perror("semop unlock"); return -1; }
    return 0;
}

SharedMemory *attach_shared_memory(void) {
    int shmid = shmget(SHM_KEY, sizeof(SharedMemory), 0666);
    if (shmid < 0) { perror("shmget (attach)"); return NULL; }
    SharedMemory *sm = (SharedMemory *)shmat(shmid, NULL, 0);
    if (sm == (SharedMemory *)-1) { perror("shmat"); return NULL; }
    return sm;
}

int k_socket(int domain, int type, int protocol) {
    (void)protocol; (void)domain;
    if (type != SOCK_KTP) { errno = EINVAL; return -1; }

    SharedMemory *sm = attach_shared_memory();
    if (!sm) { ktp_errno = ENOSPACE; return -1; }

    int semid = get_semid();
    if (semid < 0) { shmdt(sm); ktp_errno = ENOSPACE; return -1; }

    sem_lock(semid, SEM_GLOBAL);
    int idx = -1;
    for (int i = 0; i < MAX_KTP_SOCKETS; i++)
        if (sm->sockets[i].state == SLOT_FREE) { idx = i; break; }
    if (idx < 0) {
        sem_unlock(semid, SEM_GLOBAL);
        shmdt(sm); ktp_errno = ENOSPACE; return -1;
    }

    KTPSocket *ks = &sm->sockets[idx];
    memset(ks, 0, sizeof(KTPSocket));
    ks->pid                = getpid();
    ks->next_seq_to_assign = 1;
    ks->expected_seq       = 1;
    ks->swnd.size          = WINDOW_SIZE;
    ks->rwnd.size          = RECV_BUF_SIZE;
    ks->state              = SLOT_REQSOCK;
    sem_unlock(semid, SEM_GLOBAL);

    int waited = 0;
    while (ks->state != SLOT_READY) {
        usleep(10000);
        if (++waited > 500) {
            ks->state = SLOT_FREE; shmdt(sm);
            ktp_errno = ENOSPACE; return -1;
        }
    }
    ks->state = SLOT_INUSE;
    shmdt(sm);
    return idx;
}

int k_bind(int sockfd, struct sockaddr_in *src_addr,
           struct sockaddr_in *dst_addr) {
    if (sockfd < 0 || sockfd >= MAX_KTP_SOCKETS) { errno = EBADF; return -1; }
    SharedMemory *sm = attach_shared_memory();
    if (!sm) return -1;
    int semid = get_semid();
    if (semid < 0) { shmdt(sm); return -1; }

    KTPSocket *ks = &sm->sockets[sockfd];
    if (ks->state != SLOT_INUSE) { shmdt(sm); errno = EBADF; return -1; }

    sem_lock(semid, SEM_SOCKET(sockfd));
    memcpy(&ks->src_addr, src_addr, sizeof(*src_addr));
    memcpy(&ks->dst_addr, dst_addr, sizeof(*dst_addr));
    ks->bind_requested = 1;
    sem_unlock(semid, SEM_SOCKET(sockfd));

    int waited = 0;
    while (!ks->is_bound) {
        usleep(10000);
        if (++waited > 500) { shmdt(sm); return -1; }
        if (ks->bind_requested == -1) { shmdt(sm); return -1; }
    }
    shmdt(sm);
    return 0;
}

int k_sendto(int sockfd, const void *buf, size_t len) {
    (void)len;
    if (sockfd < 0 || sockfd >= MAX_KTP_SOCKETS) { errno = EBADF; return -1; }
    SharedMemory *sm = attach_shared_memory();
    if (!sm) return -1;
    int semid = get_semid();
    if (semid < 0) { shmdt(sm); return -1; }

    KTPSocket *ks = &sm->sockets[sockfd];
    if (ks->state != SLOT_INUSE || !ks->is_bound) {
        ktp_errno = ENOTBOUND; shmdt(sm); return -1;
    }

    sem_lock(semid, SEM_SOCKET(sockfd));
    if (ks->send_buf_count >= SEND_BUF_SIZE) {
        sem_unlock(semid, SEM_SOCKET(sockfd));
        shmdt(sm); ktp_errno = ENOSPACE; return -1;
    }

    int slot = (ks->send_buf_start + ks->send_buf_count) % SEND_BUF_SIZE;
    ks->send_buf[slot].is_valid = 1;
    ks->send_buf[slot].seq_num  = ks->next_seq_to_assign;
    memcpy(ks->send_buf[slot].data, buf, MSG_SIZE);
    ks->next_seq_to_assign++;   /* 16-bit: no wrap issues for normal use */
    if (ks->next_seq_to_assign == 0) ks->next_seq_to_assign = 1;
    ks->send_buf_count++;

    sem_unlock(semid, SEM_SOCKET(sockfd));
    shmdt(sm);
    return 0;
}

int k_recvfrom(int sockfd, void *buf, size_t len) {
    (void)len;
    if (sockfd < 0 || sockfd >= MAX_KTP_SOCKETS) { errno = EBADF; return -1; }
    SharedMemory *sm = attach_shared_memory();
    if (!sm) return -1;
    int semid = get_semid();
    if (semid < 0) { shmdt(sm); return -1; }

    KTPSocket *ks = &sm->sockets[sockfd];
    sem_lock(semid, SEM_SOCKET(sockfd));
    if (ks->recv_buf_count == 0) {
        sem_unlock(semid, SEM_SOCKET(sockfd));
        shmdt(sm); ktp_errno = ENOMESSAGE; return -1;
    }

    MessageSlot *slot = &ks->recv_buf[ks->recv_buf_start];
    memcpy(buf, slot->data, MSG_SIZE);
    slot->is_valid     = 0;
    ks->recv_buf_start = (ks->recv_buf_start + 1) % RECV_BUF_SIZE;
    ks->recv_buf_count--;
    ks->rwnd.size      = RECV_BUF_SIZE - ks->recv_buf_count;

    sem_unlock(semid, SEM_SOCKET(sockfd));
    shmdt(sm);
    return MSG_SIZE;
}

int k_close(int sockfd) {
    if (sockfd < 0 || sockfd >= MAX_KTP_SOCKETS) { errno = EBADF; return -1; }
    SharedMemory *sm = attach_shared_memory();
    if (!sm) return -1;
    int semid = get_semid();

    KTPSocket *ks = &sm->sockets[sockfd];
    if (ks->state == SLOT_FREE) { shmdt(sm); return 0; }

    if (semid >= 0) sem_lock(semid, SEM_GLOBAL);
    ks->state = SLOT_CLOSING;
    if (semid >= 0) sem_unlock(semid, SEM_GLOBAL);

    int waited = 0;
    while (ks->state != SLOT_FREE) {
        usleep(10000);
        if (++waited > 200) break;
    }
    shmdt(sm);
    return 0;
}
