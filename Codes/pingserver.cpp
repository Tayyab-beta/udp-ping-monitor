// UDP ping server with simulated loss and delay
// Build: g++ -std=c++17 -Wall -Wextra -pthread pingserver.cpp -o pingserver
// Run:   ./pingserver <port> <drop_percent> <max_delay_ms> [inactive_seconds]

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>

using namespace std;
using Clock = chrono::steady_clock;

struct Client {
    string name;
    int received = 0;            // all messages from this client
    int dropped = 0;             // PINGs we dropped on purpose
    Clock::time_point lastSeen;  // used to measure inactivity
    time_t lastWall = 0;         // used only for display
};

// Key is "ip:port". Only the main thread uses this table, so it needs no lock.
map<string, Client> clients;

// The main thread and the reply threads all print, so printing needs a lock.
mutex printLock;

void logLine(const string &text) {
    lock_guard<mutex> guard(printLock);
    printf("%s\n", text.c_str());
    fflush(stdout);
}

string addrToString(const sockaddr_in &addr) {
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &addr.sin_addr, ip, sizeof(ip));
    return string(ip) + ":" + to_string(ntohs(addr.sin_port));
}

void sendText(int sock, const string &text, const sockaddr_in &to) {
    if (sendto(sock, text.data(), text.size(), 0,
               (const sockaddr *)&to, sizeof(to)) < 0)
        perror("sendto");
}

// Runs in its own thread. All parameters are passed BY VALUE, so every
// thread owns a private copy of the message and the client's address.
void delayedEcho(int sock, string reply, sockaddr_in to,
                 string name, long seq, int delayMs) {
    this_thread::sleep_for(chrono::milliseconds(delayMs));
    sendText(sock, reply, to);
    logLine("Echo " + name + " seq=" + to_string(seq) +
            " (" + to_string(delayMs) + " ms)");
}

void printTable() {
    lock_guard<mutex> guard(printLock);
    printf("\n---------------- CLIENT TABLE (%zu) ----------------\n", clients.size());
    printf("%-12s %-22s %8s %8s  %s\n",
           "NAME", "ADDRESS", "RECEIVED", "DROPPED", "LAST MESSAGE");
    for (const auto &[addr, c] : clients) {
        char when[16];
        tm local{};
        localtime_r(&c.lastWall, &local);
        strftime(when, sizeof(when), "%H:%M:%S", &local);
        long ago = chrono::duration_cast<chrono::seconds>(Clock::now() - c.lastSeen).count();
        printf("%-12s %-22s %8d %8d  %s (%lds ago)\n",
               c.name.c_str(), addr.c_str(), c.received, c.dropped, when, ago);
    }
    printf("---------------------------------------------------\n\n");
    fflush(stdout);
}

void removeInactive(int inactiveSeconds) {
    auto now = Clock::now();
    for (auto it = clients.begin(); it != clients.end();) {
        if (now - it->second.lastSeen >= chrono::seconds(inactiveSeconds)) {
            logLine("LEFT " + it->second.name + " (inactive)");
            it = clients.erase(it);
        } else {
            ++it;
        }
    }
}

// Reads a whole number in [low, high], or exits with a message.
int readArg(const char *text, const char *what, long low, long high) {
    char *end;
    long v = strtol(text, &end, 10);
    if (*text == '\0' || *end != '\0' || v < low || v > high) {
        fprintf(stderr, "%s must be a number from %ld to %ld\n", what, low, high);
        exit(1);
    }
    return (int)v;
}

int main(int argc, char *argv[]) {
    if (argc < 4 || argc > 5) {
        fprintf(stderr, "Usage: %s <port> <drop_percent> <max_delay_ms> [inactive_seconds]\n", argv[0]);
        return 1;
    }
    int port = readArg(argv[1], "port", 1, 65535);
    int dropPercent = readArg(argv[2], "drop_percent", 0, 100);
    int maxDelay = readArg(argv[3], "max_delay_ms", 0, 60000);
    int inactiveSeconds = argc == 5 ? readArg(argv[4], "inactive_seconds", 1, 86400) : 15;

    // 1. Create the UDP socket and bind it to the port
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) { perror("socket"); return 1; }

    sockaddr_in server{};
    server.sin_family = AF_INET;
    server.sin_addr.s_addr = htonl(INADDR_ANY);
    server.sin_port = htons(port);
    if (bind(sock, (sockaddr *)&server, sizeof(server)) < 0) { perror("bind"); return 1; }

    // 2. Wake up at least every 200 ms, even when no message arrives, so the
    //    table is printed and inactive clients are removed on time
    timeval tv{0, 200000};
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) {
        perror("setsockopt");
        return 1;
    }

    mt19937 rng(random_device{}());
    uniform_int_distribution<int> dice(0, 99);          // for loss
    uniform_int_distribution<int> delay(0, maxDelay);   // for delay

    logLine("Server on UDP port " + to_string(port) + " | loss " + to_string(dropPercent) +
            "% | delay 0-" + to_string(maxDelay) + " ms | inactive after " +
            to_string(inactiveSeconds) + " s");

    auto nextTable = Clock::now() + chrono::seconds(5);

    while (true) {
        // 3. Periodic work, done in every round of the loop
        removeInactive(inactiveSeconds);
        if (Clock::now() >= nextTable) {
            printTable();
            nextTable += chrono::seconds(5);
        }

        // 4. Wait (at most 200 ms) for one datagram
        char buf[2048];
        sockaddr_in from{};
        socklen_t fromLen = sizeof(from);
        ssize_t n = recvfrom(sock, buf, sizeof(buf), 0, (sockaddr *)&from, &fromLen);
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                perror("recvfrom");
            continue;  // a timeout is normal: nothing arrived
        }
        string msg(buf, n);

        // 5. Split the message into words and check that it is a known command
        istringstream in(msg);
        string cmd, name;
        long seq = 0;
        double sentAt = 0;
        in >> cmd >> name;
        bool known = !name.empty() &&
                     (cmd == "HELLO" || cmd == "PING" || cmd == "LIST" || cmd == "BYE");
        if (cmd == "PING" && !(in >> seq >> sentAt)) known = false;

        // 6. Update the client table (a new ip:port is a new client)
        string key = addrToString(from);
        auto [it, isNew] = clients.try_emplace(key);
        Client &c = it->second;
        if (known) c.name = name;
        else if (isNew) c.name = "unknown";
        c.received++;
        c.lastSeen = Clock::now();
        c.lastWall = time(nullptr);
        if (isNew) logLine("JOIN " + c.name + " " + key);

        // 7. Handle the command
        if (!known) {
            sendText(sock, "ERROR unknown command", from);
        } else if (cmd == "HELLO") {
            sendText(sock, "WELCOME " + name, from);
        } else if (cmd == "LIST") {
            string reply = "CLIENTS";
            for (const auto &[addr, cl] : clients) reply += "\n" + cl.name + " " + addr;
            sendText(sock, reply, from);
        } else if (cmd == "BYE") {
            logLine("LEFT " + c.name + " (bye)");
            clients.erase(it);
        } else {  // PING
            if (dice(rng) < dropPercent) {
                c.dropped++;
                logLine("Drop " + name + " seq=" + to_string(seq));
            } else {
                // Everything after the word PING is echoed back unchanged
                string reply = "ECHO" + msg.substr(msg.find("PING") + 4);
                thread(delayedEcho, sock, reply, from, name, seq, delay(rng)).detach();
            }
        }
    }
}
