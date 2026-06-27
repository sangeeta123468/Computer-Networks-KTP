/*

Mini Project 1 Submission - initksocket.c
CS39006: Networks Laboratory - Spring 2025-26
Group Details:
Member 1 Name: <Smriti>
Member 1 Roll number: <23CS30053>
Member 2 Name: <Sangeeta Kumari Mandal>
Member 2 Roll number: <23CS30047>
*/
#include "ksocket.h"
#include <sys/wait.h>

#if defined(__linux__)
union semun { int val; struct semid_ds *buf; unsigned short *array; };
#endif

static int g_shmid = -1, g_semid = -1;

/* ---- IPC setup ---- */
static SharedMemory *create_and_init_shm(int *semid_out)
{
    int old = shmget(SHM_KEY, 0, 0666);
    if (old >= 0) { shmctl(old, IPC_RMID, NULL); printf("[init] Removed stale shm.\n"); }

    int shmid = shmget(SHM_KEY, sizeof(SharedMemory), IPC_CREAT|IPC_EXCL|0666);
    if (shmid < 0) { perror("shmget"); return NULL; }
    SharedMemory *sm = (SharedMemory*)shmat(shmid, NULL, 0);
    if (sm == (SharedMemory*)-1) { perror("shmat"); return NULL; }
    memset(sm, 0, sizeof(SharedMemory));
    g_shmid = shmid;
    printf("[init] shm: shmid=%d size=%zu\n", shmid, sizeof(SharedMemory));

    int old_sem = semget(SEM_KEY, 0, 0666);
    if (old_sem >= 0) { semctl(old_sem, 0, IPC_RMID); printf("[init] Removed stale sem.\n"); }
    int semid = semget(SEM_KEY, SEM_COUNT, IPC_CREAT|IPC_EXCL|0666);
    if (semid < 0) { perror("semget"); shmdt(sm); return NULL; }

    union semun su;
    unsigned short vals[SEM_COUNT];
    for (int i = 0; i < SEM_COUNT; i++) vals[i] = 1;
    su.array = vals;
    semctl(semid, 0, SETALL, su);
    g_semid = semid;
    printf("[init] sem: semid=%d\n", semid);
    *semid_out = semid;
    return sm;
}

/* ---- send ACK helper ---- */
static void send_ack(KTPSocket *ks, uint8_t type, uint16_t seq, int rwnd)
{
    char seg[KTP_SEG_SIZE];
    memset(seg, 0, KTP_SEG_SIZE);
    KTPHeader hdr;
    hdr.type      = type;
    hdr.rwnd_size = (uint8_t)(rwnd > 255 ? 255 : rwnd);
    hdr.seq_num   = htons(seq);   /* network byte order */
    memcpy(seg, &hdr, sizeof(hdr));
    sendto(ks->udp_sock_fd, seg, KTP_SEG_SIZE, 0,
           (struct sockaddr*)&ks->dst_addr, sizeof(ks->dst_addr));
}

/* Thread R*/

static void *thread_R(void *arg)
{
    SharedMemory *sm = (SharedMemory*)arg;
    int semid = get_semid();
    srand((unsigned)time(NULL) ^ (unsigned)(uintptr_t)pthread_self());
    printf("[R] Thread R started\n");

    while (1) {
        /* Handle state transitions */
        for (int i = 0; i < MAX_KTP_SOCKETS; i++) {
            KTPSocket *ks = &sm->sockets[i];
            if (ks->state == SLOT_REQSOCK) {
                int fd = socket(AF_INET, SOCK_DGRAM, 0);
                ks->udp_sock_fd = (fd < 0) ? -1 : fd;
                ks->state = (fd < 0) ? SLOT_FREE : SLOT_READY;
                if (fd >= 0) printf("[R] Socket %d: fd=%d created\n", i, fd);
            }
            if (ks->state == SLOT_INUSE && ks->bind_requested == 1) {
                int r = bind(ks->udp_sock_fd,
                             (struct sockaddr*)&ks->src_addr, sizeof(ks->src_addr));
                if (r < 0) { perror("[R] bind"); ks->bind_requested = -1; }
                else {
                    ks->bind_requested = 0; ks->is_bound = 1;
                    printf("[R] Socket %d: bound %s:%d\n", i,
                           inet_ntoa(ks->src_addr.sin_addr),
                           ntohs(ks->src_addr.sin_port));
                }
            }
            if (ks->state == SLOT_CLOSING) {
                close(ks->udp_sock_fd);
                printf("[R] Socket %d: closed fd=%d\n", i, ks->udp_sock_fd);
                memset(ks, 0, sizeof(KTPSocket));
                ks->state = SLOT_FREE;
            }
        }

        /* Build fd_set */
        fd_set fds; FD_ZERO(&fds);
        int maxfd = -1;
        for (int i = 0; i < MAX_KTP_SOCKETS; i++) {
            KTPSocket *ks = &sm->sockets[i];
            if (ks->state == SLOT_INUSE && ks->is_bound && ks->udp_sock_fd > 0) {
                FD_SET(ks->udp_sock_fd, &fds);
                if (ks->udp_sock_fd > maxfd) maxfd = ks->udp_sock_fd;
            }
        }
        if (maxfd < 0) { usleep(10000); continue; }

        struct timeval tv = {0, 100000};
        int ret = select(maxfd+1, &fds, NULL, NULL, &tv);
        if (ret < 0) { if (errno==EINTR) continue; continue; }

        /* Timeout: send DUP-ACK if nospace cleared */
        if (ret == 0) {
            for (int i = 0; i < MAX_KTP_SOCKETS; i++) {
                KTPSocket *ks = &sm->sockets[i];
                if (ks->state != SLOT_INUSE || !ks->is_bound) continue;
                sem_lock(semid, SEM_SOCKET(i));
                int flag = ks->nospace_flag;
                int free = RECV_BUF_SIZE - ks->recv_buf_count;
                uint16_t last = ks->last_inorder_seq;
                if (flag && free > 0) {
                    ks->nospace_flag = 0;
                    ks->rwnd.size = free;
                }
                sem_unlock(semid, SEM_SOCKET(i));
                if (flag && free > 0) {
                    send_ack(&sm->sockets[i], KTP_DUP_ACK, last, free);
                    printf("[R] Socket %d: nospace cleared DUP-ACK seq=%u rwnd=%d\n",
                           i, last, free);
                }
            }
            continue;
        }

        /* Process packets */
        for (int i = 0; i < MAX_KTP_SOCKETS; i++) {
            KTPSocket *ks = &sm->sockets[i];
            if (ks->state != SLOT_INUSE || !ks->is_bound) continue;
            if (!FD_ISSET(ks->udp_sock_fd, &fds)) continue;

            char seg[KTP_SEG_SIZE + 64];
            struct sockaddr_in sender; socklen_t slen = sizeof(sender);
            ssize_t n = recvfrom(ks->udp_sock_fd, seg, sizeof(seg), 0,
                                 (struct sockaddr*)&sender, &slen);
            if (n <= 0) continue;

            if (dropMessage(DROP_PROB)) {
                printf("[R] Socket %d: DROPPED\n", i); continue;
            }
            if (n < (ssize_t)sizeof(KTPHeader)) continue;

            KTPHeader *hdr = (KTPHeader*)seg;
            uint16_t seq  = ntohs(hdr->seq_num);  /* host byte order */

            /* ---- DATA ---- */
            if (hdr->type == KTP_DATA) {
                printf("[R] Socket %d: DATA seq=%u exp=%u\n", i, seq, ks->expected_seq);
                sem_lock(semid, SEM_SOCKET(i));

                int freespc = RECV_BUF_SIZE - ks->recv_buf_count;

                /* Duplicate check - only in ooo_buf and unconsumed recv_buf */
                int is_dup = 0;
                for (int b = 0; b < RECV_BUF_SIZE && !is_dup; b++)
                    if (ks->ooo_buf[b].is_valid && ks->ooo_buf[b].seq_num == seq)
                        is_dup = 1;
                for (int b = 0; b < ks->recv_buf_count && !is_dup; b++) {
                    int idx = (ks->recv_buf_start + b) % RECV_BUF_SIZE;
                    if (ks->recv_buf[idx].is_valid && ks->recv_buf[idx].seq_num == seq)
                        is_dup = 1;
                }
                if (is_dup) {
                    printf("[R] Socket %d: dup seq=%u\n", i, seq);
                    sem_unlock(semid, SEM_SOCKET(i)); continue;
                }

                /* Window check: seq must be in [expected, expected+rwnd)
                 * Special case: always accept seq==expected even if rwnd=0,
                 * so sender can make progress after a nospace stall. */
                int in_win = (seq == ks->expected_seq) ||
                             (ks->rwnd.size > 0 &&
                              seq >= ks->expected_seq &&
                              seq < ks->expected_seq + (uint16_t)ks->rwnd.size);
                if (!in_win || freespc == 0) {
                    if (freespc == 0) {
                        /* Buffer full: set flag, drop packet.
                         * The select() timeout handler will send DUP-ACK
                         * with updated rwnd once app drains the buffer.
                         * We do NOT send rwnd=0 immediately to avoid
                         * permanent sender deadlock. */
                        ks->nospace_flag = 1;
                        sem_unlock(semid, SEM_SOCKET(i));
                        printf("[R] Socket %d: buf full, dropping seq=%u\n", i, seq);
                    } else {
                        /* seq < expected_seq: already received, send re-ACK
                         * so sender can slide its window forward */
                        if (seq < ks->expected_seq) {
                            uint16_t last = ks->last_inorder_seq;
                            int rwnd_sz   = ks->rwnd.size;
                            printf("[R] Socket %d: seq=%u already received (exp=%u), re-ACK\n",
                                   i, seq, ks->expected_seq);
                            sem_unlock(semid, SEM_SOCKET(i));
                            send_ack(ks, KTP_ACK, last, rwnd_sz);
                        } else {
                            printf("[R] Socket %d: seq=%u out-of-window [%u,%u)\n",
                                   i, seq, ks->expected_seq,
                                   ks->expected_seq + ks->rwnd.size);
                            sem_unlock(semid, SEM_SOCKET(i));
                        }
                    }
                    continue;
                }

                if (seq == ks->expected_seq) {
                    /* In-order: add to ordered recv_buf tail */
                    int tail = (ks->recv_buf_start + ks->recv_buf_count) % RECV_BUF_SIZE;
                    ks->recv_buf[tail].is_valid = 1;
                    ks->recv_buf[tail].seq_num  = seq;
                    memcpy(ks->recv_buf[tail].data, seg+sizeof(KTPHeader), MSG_SIZE);
                    ks->recv_buf_count++;
                    ks->last_inorder_seq = seq;
                    ks->expected_seq++;
                    if (ks->expected_seq == 0) ks->expected_seq = 1;

                    /* Pull consecutive ooo msgs */
                    int pulled = 1;
                    while (pulled && ks->recv_buf_count < RECV_BUF_SIZE) {
                        pulled = 0;
                        for (int b = 0; b < 400; b++) {
                            if (ks->ooo_buf[b].is_valid &&
                                ks->ooo_buf[b].seq_num == ks->expected_seq) {
                                int t = (ks->recv_buf_start+ks->recv_buf_count)%RECV_BUF_SIZE;
                                memcpy(&ks->recv_buf[t], &ks->ooo_buf[b], sizeof(MessageSlot));
                                ks->ooo_buf[b].is_valid = 0;
                                ks->recv_buf_count++;
                                ks->last_inorder_seq = ks->expected_seq;
                                ks->expected_seq++;
                                if (ks->expected_seq == 0) ks->expected_seq = 1;
                                pulled = 1; break;
                            }
                        }
                    }
                    ks->rwnd.size = RECV_BUF_SIZE - ks->recv_buf_count;
                    uint16_t ack_seq = ks->last_inorder_seq;
                    int rwnd_sz = ks->rwnd.size;
                    sem_unlock(semid, SEM_SOCKET(i));
                    send_ack(ks, KTP_ACK, ack_seq, rwnd_sz);
                    printf("[R] Socket %d: ACK seq=%u rwnd=%d exp=%u\n",
                           i, ack_seq, rwnd_sz, ks->expected_seq);
                } else {
                    /* Out-of-order: store in ooo_buf */
                    int stored = 0;
                    for (int b = 0; b < 400; b++) {
                        if (!ks->ooo_buf[b].is_valid) {
                            ks->ooo_buf[b].is_valid = 1;
                            ks->ooo_buf[b].seq_num  = seq;
                            memcpy(ks->ooo_buf[b].data, seg+sizeof(KTPHeader), MSG_SIZE);
                            stored = 1; break;
                        }
                    }
                    printf("[R] Socket %d: OOO seq=%u exp=%u %s\n", i, seq,
                           ks->expected_seq, stored?"buffered":"dropped(ooo full)");
                    sem_unlock(semid, SEM_SOCKET(i));
                }
            }

            /* ---- ACK ---- */
            else if (hdr->type == KTP_ACK) {
                int new_rwnd = hdr->rwnd_size;
                printf("[R] Socket %d: ACK ack_seq=%u rwnd=%d\n", i, seq, new_rwnd);
                sem_lock(semid, SEM_SOCKET(i));

                /* Remove all msgs with seq_num <= ack_seq */
                while (ks->send_buf_count > 0) {
                    MessageSlot *ms = &ks->send_buf[ks->send_buf_start];
                    if (!ms->is_valid) {
                        ks->send_buf_start = (ks->send_buf_start+1)%SEND_BUF_SIZE;
                        ks->send_buf_count--; continue;
                    }
                    if (ms->seq_num <= seq) {
                        ms->is_valid = 0;
                        ks->send_buf_start = (ks->send_buf_start+1)%SEND_BUF_SIZE;
                        ks->send_buf_count--;
                    } else break;
                }
                /* Slide swnd */
                int nc = 0; uint16_t ns[10];
                for (int w = 0; w < ks->swnd.count; w++)
                    if (ks->swnd.seq_nums[w] > seq) ns[nc++] = ks->swnd.seq_nums[w];
                ks->swnd.count = nc;
                memcpy(ks->swnd.seq_nums, ns, nc * sizeof(uint16_t));
                ks->swnd.size = (new_rwnd > WINDOW_SIZE) ? WINDOW_SIZE : new_rwnd;
                sem_unlock(semid, SEM_SOCKET(i));
            }

            /* ---- DUP-ACK ---- */
            else if (hdr->type == KTP_DUP_ACK) {
                int new_rwnd = hdr->rwnd_size;
                printf("[R] Socket %d: DUP-ACK rwnd=%d\n", i, new_rwnd);
                sem_lock(semid, SEM_SOCKET(i));
                ks->swnd.size = (new_rwnd > WINDOW_SIZE) ? WINDOW_SIZE : new_rwnd;
                sem_unlock(semid, SEM_SOCKET(i));
            }
        }
    }
    return NULL;
}

/* Thread S */

static void *thread_S(void *arg)
{
    SharedMemory *sm = (SharedMemory*)arg;
    int semid = get_semid();
    printf("[S] Thread S started (T=%ds sleep=%ds)\n", T, T/2);

    while (1) {
        struct timespec ts = {T/4 > 0 ? T/4 : 1, 0};
        nanosleep(&ts, NULL);
        struct timeval now; gettimeofday(&now, NULL);

        for (int i = 0; i < MAX_KTP_SOCKETS; i++) {
            KTPSocket *ks = &sm->sockets[i];
            if (ks->state != SLOT_INUSE || !ks->is_bound) continue;
            sem_lock(semid, SEM_SOCKET(i));

            /* Retransmit on timeout */
            if (ks->swnd.count > 0) {
                double el = (double)(now.tv_sec - ks->swnd.last_sent_time.tv_sec)
                          + (double)(now.tv_usec - ks->swnd.last_sent_time.tv_usec)/1e6;
                if (el >= (double)T) {
                    /* If window is stuck at 0, force open to 1 to recover */
                    if (ks->swnd.size == 0) {
                        ks->swnd.size = 1;
                        printf("[S] Socket %d: window=0 timeout, forcing size=1\n", i);
                    }
                    printf("[S] Socket %d: TIMEOUT %.1fs retransmit %d\n",
                           i, el, ks->swnd.count);
                    for (int w = 0; w < ks->swnd.count; w++) {
                        uint16_t seq = ks->swnd.seq_nums[w];
                        for (int b = 0; b < SEND_BUF_SIZE; b++) {
                            int bi = (ks->send_buf_start+b)%SEND_BUF_SIZE;
                            if (ks->send_buf[bi].is_valid &&
                                ks->send_buf[bi].seq_num == seq) {
                                char seg[KTP_SEG_SIZE];
                                KTPHeader h = {KTP_DATA, 0, htons(seq)};
                                memcpy(seg, &h, sizeof(h));
                                memcpy(seg+sizeof(h), ks->send_buf[bi].data, MSG_SIZE);
                                sendto(ks->udp_sock_fd, seg, KTP_SEG_SIZE, 0,
                                       (struct sockaddr*)&ks->dst_addr,
                                       sizeof(ks->dst_addr));
                                break;
                            }
                        }
                    }
                    gettimeofday(&ks->swnd.last_sent_time, NULL);
                }
            }

            /* Send new messages */
            while (ks->swnd.count < ks->swnd.size && ks->send_buf_count > 0) {
                MessageSlot *ms = NULL;
                for (int b = 0; b < ks->send_buf_count; b++) {
                    int bi = (ks->send_buf_start+b)%SEND_BUF_SIZE;
                    if (!ks->send_buf[bi].is_valid) continue;
                    uint16_t s = ks->send_buf[bi].seq_num;
                    int in_sw = 0;
                    for (int w = 0; w < ks->swnd.count; w++)
                        if (ks->swnd.seq_nums[w] == s) { in_sw=1; break; }
                    if (!in_sw) { ms = &ks->send_buf[bi]; break; }
                }
                if (!ms) break;

                char seg[KTP_SEG_SIZE];
                KTPHeader h = {KTP_DATA, 0, htons(ms->seq_num)};
                memcpy(seg, &h, sizeof(h));
                memcpy(seg+sizeof(h), ms->data, MSG_SIZE);
                sendto(ks->udp_sock_fd, seg, KTP_SEG_SIZE, 0,
                       (struct sockaddr*)&ks->dst_addr, sizeof(ks->dst_addr));
                printf("[S] Socket %d: SENT seq=%u swnd=%d/%d\n",
                       i, ms->seq_num, ks->swnd.count+1, ks->swnd.size);
                ks->swnd.seq_nums[ks->swnd.count++] = ms->seq_num;
                gettimeofday(&ks->swnd.last_sent_time, NULL);
            }

            sem_unlock(semid, SEM_SOCKET(i));
        }
    }
    return NULL;
}

/* 
Garbage collector
  */
static void garbage_collector(void)
{
    printf("[GC] started pid=%d\n", getpid());
    while (1) {
        sleep(5);
        SharedMemory *sm = attach_shared_memory();
        if (!sm) continue;
        int semid = get_semid();
        if (semid < 0) { shmdt(sm); continue; }
        sem_lock(semid, SEM_GLOBAL);
        for (int i = 0; i < MAX_KTP_SOCKETS; i++) {
            KTPSocket *ks = &sm->sockets[i];
            if (ks->state == SLOT_FREE) continue;
            if (kill(ks->pid, 0) < 0 && errno == ESRCH) {
                printf("[GC] Socket %d: owner %d dead\n", i, ks->pid);
                close(ks->udp_sock_fd);
                memset(ks, 0, sizeof(KTPSocket));
                ks->state = SLOT_FREE;
            }
        }
        sem_unlock(semid, SEM_GLOBAL);
        shmdt(sm);
    }
}

static void cleanup_handler(int sig) {
    (void)sig;
    printf("\n[init] Cleaning up...\n");
    if (g_semid >= 0) semctl(g_semid, 0, IPC_RMID);
    if (g_shmid >= 0) shmctl(g_shmid, IPC_RMID, NULL);
    exit(0);
}

int main(void)
{
    printf("[init] KTP init started pid=%d\n", getpid());
    printf("[init] SharedMemory size=%zu\n", sizeof(SharedMemory));

    int semid = -1;
    SharedMemory *sm = create_and_init_shm(&semid);
    if (!sm) return 1;

    signal(SIGINT, cleanup_handler);
    signal(SIGTERM, cleanup_handler);

    pid_t gc = fork();
    if (gc == 0) { shmdt(sm); garbage_collector(); exit(0); }

    pthread_t r_tid, s_tid;
    pthread_create(&r_tid, NULL, thread_R, sm);
    pthread_create(&s_tid, NULL, thread_S, sm);
    printf("[init] Ready. Press Ctrl-C to stop.\n");
    pthread_join(r_tid, NULL);
    pthread_join(s_tid, NULL);
    kill(gc, SIGTERM);
    waitpid(gc, NULL, 0);
    return 0;
}
