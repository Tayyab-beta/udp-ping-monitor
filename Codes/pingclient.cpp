// UDP ping client
// Build: g++ -std=c++17 -Wall -Wextra pingclient.cpp -o pingclient
// Run:   ./pingclient <server_ip> <port> <name>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

using namespace std;
using Clock = chrono::steady_clock;

int sock;
sockaddr_in server{};
string myName;
long nextSeq = 1;  // never reset, so numbering continues across ping commands

// Current time in milliseconds since 1970, with a fraction
double nowMs() {
    return chrono::duration<double, milli>(
               chrono::system_clock::now().time_since_epoch()).count();
}

void sendText(const string &text) {
    if (sendto(sock, text.data(), text.size(), 0,
               (sockaddr *)&server, sizeof(server)) < 0)
        perror("sendto");
}

// Waits for one datagram until the deadline. Returns false on timeout.
// The socket timeout is set to the time that REMAINS, so a late reply that
// arrives in the middle does not restart the full wait.
bool receiveUntil(Clock::time_point deadline, string &msg) {
    while (true) {
        auto left = chrono::duration_cast<chrono::microseconds>(deadline - Clock::now()).count();
        if (left <= 0) return false;  // also avoids {0,0}, which means "wait forever"

        timeval tv{};
        tv.tv_sec = left / 1000000;
        tv.tv_usec = left % 1000000;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        char buf[65536];
        ssize_t n = recvfrom(sock, buf, sizeof(buf), 0, nullptr, nullptr);
        if (n >= 0) {
            msg.assign(buf, n);
            return true;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
        perror("recvfrom");
        return false;
    }
}

// Reads "ECHO name seq time". Returns false for any other message.
bool parseEcho(const string &msg, long &seq, double &sentAt) {
    istringstream in(msg);
    string word, name;
    return (in >> word >> name >> seq >> sentAt) && word == "ECHO";
}

void printLate(long seq) {
    printf("late reply seq=%ld (discarded)\n", seq);
    fflush(stdout);
}

// Sends a request and waits up to 1 s for a reply that starts with `expected`
void request(const string &text, const string &expected) {
    sendText(text);
    auto deadline = Clock::now() + chrono::seconds(1);
    string msg;
    long seq;
    double sentAt;
    while (receiveUntil(deadline, msg)) {
        if (msg.rfind(expected, 0) == 0) {
            printf("%s\n", msg.c_str());
            return;
        }
        if (parseEcho(msg, seq, sentAt)) printLate(seq);
    }
    printf("no reply from server\n");
}

void ping(int n) {
    int received = 0, late = 0;
    double minRtt = 0, maxRtt = 0, sumRtt = 0;
    long firstSeq = nextSeq;
    string msg;
    long echoSeq;
    double sentAt;

    for (int i = 0; i < n; i++) {
        long seq = nextSeq++;
        char probe[512];
        snprintf(probe, sizeof(probe), "PING %s %ld %.3f", myName.c_str(), seq, nowMs());
        sendText(probe);

        auto deadline = Clock::now() + chrono::seconds(1);
        bool finished = false;
        while (!finished && receiveUntil(deadline, msg)) {
            double arrival = nowMs();
            if (!parseEcho(msg, echoSeq, sentAt)) continue;
            double rtt = arrival - sentAt;
            if (echoSeq == seq && rtt > 1000) {
                // The kernel can wake us a few ms after the 1 s limit, so a
                // reply that just missed the limit is handled here as late
                printf("timeout seq=%ld\n", seq);
                printLate(seq);
                late++;
                finished = true;
            } else if (echoSeq == seq) {  // the reply to THIS probe
                printf("reply seq=%ld time=%.3f ms\n", seq, rtt);
                minRtt = received == 0 ? rtt : min(minRtt, rtt);
                maxRtt = received == 0 ? rtt : max(maxRtt, rtt);
                sumRtt += rtt;
                received++;
                finished = true;
            } else {               // the reply to an OLDER probe
                printLate(echoSeq);
                if (echoSeq >= firstSeq) late++;
            }
        }
        if (!finished) printf("timeout seq=%ld\n", seq);
        fflush(stdout);
    }

    // Some timed-out probes may still be on their way back. Listen for up to
    // 1 more second so that the late count in the summary is complete.
    auto deadline = Clock::now() + chrono::seconds(1);
    while (received + late < n && receiveUntil(deadline, msg)) {
        if (!parseEcho(msg, echoSeq, sentAt)) continue;
        printLate(echoSeq);
        if (echoSeq >= firstSeq) late++;
    }

    printf("\n--- ping summary for %s ---\n", myName.c_str());
    printf("sent=%d received=%d loss=%.1f%% late=%d\n",
           n, received, 100.0 * (n - received) / n, late);
    if (received > 0)
        printf("RTT min/avg/max = %.3f/%.3f/%.3f ms\n\n", minRtt, sumRtt / received, maxRtt);
    else
        printf("RTT min/avg/max = n/a (no replies)\n\n");
}

int main(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <server_ip> <port> <name>\n", argv[0]);
        return 1;
    }
    int port = atoi(argv[2]);
    myName = argv[3];
    server.sin_family = AF_INET;
    server.sin_port = htons(port);
    if (port < 1 || port > 65535 || inet_pton(AF_INET, argv[1], &server.sin_addr) != 1) {
        fprintf(stderr, "Invalid IP address or port\n");
        return 1;
    }
    if (myName.empty() || myName.size() > 50 || myName.find_first_of(" \t\n") != string::npos) {
        fprintf(stderr, "Name must be one word of at most 50 characters\n");
        return 1;
    }

    // No bind(): the OS picks a free port at the first sendto()
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) { perror("socket"); return 1; }

    request("HELLO " + myName, "WELCOME");
    printf("Commands: ping <n>, list, quit\n");

    string line;
    while (true) {
        cout << "> " << flush;
        if (!getline(cin, line)) break;  // Ctrl+D works like quit
        istringstream in(line);
        string cmd, extra;
        int n;
        if (!(in >> cmd)) continue;
        if (cmd == "ping") {
            if (in >> n && n > 0 && !(in >> extra)) ping(n);
            else printf("Usage: ping <n>  (n is 1 or more)\n");
        } else if (cmd == "list") {
            request("LIST " + myName, "CLIENTS");
        } else if (cmd == "quit") {
            break;
        } else {
            printf("Unknown command. Use: ping <n>, list, quit\n");
        }
    }
    sendText("BYE " + myName);
    close(sock);
    return 0;
}
