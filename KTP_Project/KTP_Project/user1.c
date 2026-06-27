/*

Group Details:
Member 1 Name: <Smriti>
Member 1 Roll number: <23CS30053>
Member 2 Name: <Sangeeta Kumari Mandal>
Member 2 Roll number: <23CS30047>

*/

#include "ksocket.h"
#include <sys/stat.h>

#define SLEEP_US  50000   /* 50 ms between k_sendto retries */

int main(int argc, char *argv[])
{
    if (argc != 6) {
        fprintf(stderr,
                "Usage: %s <src_ip> <src_port> <dst_ip> <dst_port> <file>\n",
                argv[0]);
        return 1;
    }

    const char *src_ip   = argv[1];
    int         src_port = atoi(argv[2]);
    const char *dst_ip   = argv[3];
    int         dst_port = atoi(argv[4]);
    const char *filename = argv[5];

    srand((unsigned)time(NULL));

    /*  Open file */
    FILE *fp = fopen(filename, "rb");
    if (!fp) { perror("fopen"); return 1; }

    struct stat st;
    stat(filename, &st);
    printf("[user1] Sending file '%s' (%ld bytes)\n",
           filename, (long)st.st_size);

    /* Create KTP socket */
    int sock = k_socket(AF_INET, SOCK_KTP, 0);
    if (sock < 0) {
        fprintf(stderr, "[user1] k_socket failed (ktp_errno=%d)\n", ktp_errno);
        fclose(fp);
        return 1;
    }
    printf("[user1] KTP socket id = %d\n", sock);

    /* Bind */
    struct sockaddr_in src, dst;
    memset(&src, 0, sizeof(src));
    src.sin_family      = AF_INET;
    src.sin_port        = htons(src_port);
    src.sin_addr.s_addr = inet_addr(src_ip);

    memset(&dst, 0, sizeof(dst));
    dst.sin_family      = AF_INET;
    dst.sin_port        = htons(dst_port);
    dst.sin_addr.s_addr = inet_addr(dst_ip);

    if (k_bind(sock, &src, &dst) < 0) {
        fprintf(stderr, "[user1] k_bind failed\n");
        k_close(sock);
        fclose(fp);
        return 1;
    }
    printf("[user1] Bound: %s:%d -> %s:%d\n",
           src_ip, src_port, dst_ip, dst_port);

    /* Give initksocket time to pick up the new socket */
    sleep(1);

    /* Send file in MSG_SIZE chunks  */
    char buf[MSG_SIZE];
    long total_sent = 0;
    int  msg_count  = 0;

    while (!feof(fp)) {
        memset(buf, 0, MSG_SIZE);
        size_t nread = fread(buf, 1, MSG_SIZE, fp);
        if (nread == 0) break;

        /* Retry until there is space in the send buffer */
        int ret;
        do {
            ret = k_sendto(sock, buf, MSG_SIZE);
            if (ret < 0) {
                if (ktp_errno == ENOSPACE)
                    usleep(SLEEP_US);
                else {
                    fprintf(stderr, "[user1] k_sendto error %d\n", ktp_errno);
                    goto done;
                }
            }
        } while (ret < 0);

        total_sent += nread;
        msg_count++;
        printf("[user1] Queued message %d (%zu bytes)\n", msg_count, nread);
    }

done:
    printf("[user1] All %d messages queued (%ld bytes total).\n",
           msg_count, total_sent);
    printf("[user1] Waiting for transmission to complete...\n");

    /*
     * Wait until send buffer drains (init's thread S will transmit and
     * get ACKs).  We poll the shared memory via k_sendto returning
     * ENOSPACE: when it no longer does, the buffer is drained.
     * A simple fixed sleep is good enough for testing.
     */
    sleep(90);

    k_close(sock);
    fclose(fp);
    printf("[user1] Done.\n");
    return 0;
}
