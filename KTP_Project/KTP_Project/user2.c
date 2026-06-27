/*

Group Details:
Member 1 Name: <Smriti>
Member 1 Roll number: <23CS30053>
Member 2 Name: <Sangeeta Kumari Mandal>
Member 2 Roll number: <23CS30047>

*/

#include "ksocket.h"

#define SLEEP_US     1000   /* 50 ms between k_recvfrom retries */
#define IDLE_TIMEOUT 120      /* Seconds with no new message before exit */

int main(int argc, char *argv[])
{
    if (argc != 6) {
        fprintf(stderr,
                "Usage: %s <src_ip> <src_port> <dst_ip> <dst_port> <outfile>\n",
                argv[0]);
        return 1;
    }

    const char *src_ip   = argv[1];
    int         src_port = atoi(argv[2]);
    const char *dst_ip   = argv[3];
    int         dst_port = atoi(argv[4]);
    const char *outfile  = argv[5];

    srand((unsigned)time(NULL));

    /* Open output file */
    FILE *fp = fopen(outfile, "wb");
    if (!fp) { perror("fopen"); return 1; }
    printf("[user2] Writing received data to '%s'\n", outfile);

    /*  Create KTP socket */
    int sock = k_socket(AF_INET, SOCK_KTP, 0);
    if (sock < 0) {
        fprintf(stderr, "[user2] k_socket failed (ktp_errno=%d)\n", ktp_errno);
        fclose(fp);
        return 1;
    }
    printf("[user2] KTP socket id = %d\n", sock);

    /*  Bind */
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
        fprintf(stderr, "[user2] k_bind failed\n");
        k_close(sock);
        fclose(fp);
        return 1;
    }
    printf("[user2] Bound: %s:%d <- %s:%d\n",
           src_ip, src_port, dst_ip, dst_port);

    /*  Receive loop  */
    char  buf[MSG_SIZE];
    long  total_recv = 0;
    int   msg_count  = 0;
    time_t last_recv = time(NULL);

    while (1) {
        memset(buf, 0, MSG_SIZE);
        int ret = k_recvfrom(sock, buf, MSG_SIZE);
        if (ret > 0) {
            fwrite(buf, 1, MSG_SIZE, fp);
            fflush(fp);
            total_recv += MSG_SIZE;
            msg_count++;
            last_recv = time(NULL);
            printf("[user2] Received message %d\n", msg_count);
        } else {
            /* No message – check idle timeout */
            if (time(NULL) - last_recv >= IDLE_TIMEOUT && msg_count > 0) {
                printf("[user2] No message for %d seconds, assuming done.\n",
                       IDLE_TIMEOUT);
                break;
            }
            usleep(SLEEP_US);
        }
    }

    printf("[user2] Received %d messages (%ld bytes total).\n",
           msg_count, total_recv);

    k_close(sock);
    fclose(fp);
    printf("[user2] Done. Output saved to '%s'\n", outfile);
    return 0;
}
