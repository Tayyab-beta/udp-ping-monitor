# UDP Ping Monitor with Simulated Delay and Loss

A ping-like client and server over UDP, written in C++17 for Linux with Berkeley sockets. The server imitates an unreliable network by dropping some probes and delaying the rest by a random time. The client measures the round-trip time (RTT), detects timeouts, and recognises replies that arrive too late.

**Course:** EC-330 Computer Networks, Lab Final (Syndicate B)
**Author:** Muhammad Tayyab (Reg. No. 519781)
**Institution:** College of E&ME, NUST, Rawalpindi

## Features

**Server**
- Keeps a client table: name, address, messages received, probes dropped, time of last message
- Prints the table every 5 seconds
- Removes clients that send `BYE` or stay silent for too long (15 s by default)
- Drops each `PING` with a chosen probability
- Delays each reply in its own thread, so one slow reply never blocks other clients

**Client**
- Commands: `ping <n>`, `list`, `quit`
- Waits at most 1 second for each reply
- Continues sequence numbers across `ping` commands
- Detects late replies and never counts them for another probe
- Prints a summary: sent, received, loss, late replies, and min/avg/max RTT

## Repository structure

```text
.
├── Codes/
│   ├── pingserver.cpp      # UDP ping server
│   ├── pingclient.cpp      # UDP ping client
│   └── capture.pcap        # Packet capture from Test 3
├── Screenshots/            # Test evidence (S1 to S15)
├── Lab_Final_Syndicate_B_UDP_Ping_Monitor.pdf
├── .gitignore
└── README.md
```

## Build

Requires Linux (or WSL) and a C++17 compiler.

```bash
sudo apt install -y g++
cd Codes
g++ -std=c++17 -Wall -Wextra -pthread pingserver.cpp -o pingserver
g++ -std=c++17 -Wall -Wextra pingclient.cpp -o pingclient
```

## Run

Start the server in one terminal:

```bash
# ./pingserver <port> <drop_percent> <max_delay_ms> [inactive_seconds]
./pingserver 49781 5 1500 15
```

Start each client in another terminal:

```bash
# ./pingclient <server_ip> <port> <name>
./pingclient 127.0.0.1 49781 ali
```

| Client command | Action |
|---|---|
| `ping <n>` | Sends `n` probes one after another, then prints a summary |
| `list` | Shows the clients currently in the server's table |
| `quit` | Sends `BYE` and exits |

## Message format

Every message is one plain-text UDP datagram.

| Client to server | Server to client |
|---|---|
| `HELLO ali` | `WELCOME ali` |
| `PING ali 3 1765290000123.456` | `ECHO ali 3 1765290000123.456`, or nothing if dropped |
| `LIST ali` | `CLIENTS`, then one `name ip:port` line per client |
| `BYE ali` | No reply |
| Anything else | `ERROR unknown command` |

## How it works

- **RTT:** the client puts the send time in the `PING`, and the server echoes it unchanged. RTT is the current time minus that send time. Both times come from the client's clock, so the two machines' clocks do not need to match.
- **Server loop:** `SO_RCVTIMEO` wakes the main thread at least every 200 ms, so it can print the table and remove inactive clients even when no messages arrive.
- **Delayed replies:** each reply thread has its own copy of the message and the client's address. It sleeps for the random delay, then sends the echo.
- **Thread safety:** only the main thread uses the client table, so it needs no lock. A mutex protects console output, which several threads share.
- **Late replies:** the client compares the sequence number in each echo with the probe it is waiting for. An older number is printed as late and discarded.
- **Loss:** a probe whose reply is late counts as lost, so measured loss can be higher than `drop_percent`.

## Test results

| Test | Server settings | Client | Sent | Received | Loss | Late | RTT min/avg/max (ms) |
|---|---|---|---|---|---|---|---|
| 1. Two clients | 5% drop, 0–1500 ms | ali | 20 | 12 | 40% | 8 | 21.580 / 384.515 / 932.177 |
| 1. Two clients | 5% drop, 0–1500 ms | sara | 10 | 5 | 50% | 5 | 54.652 / 508.005 / 701.990 |
| 2. Ideal network | 0% drop, 0 ms | ali | 10 | 10 | 0% | 0 | 0.152 / 0.207 / 0.414 |
| 3. Packet capture | 30% drop, 0–500 ms | ali | 10 | 5 | 50% | 0 | 8.363 / 150.084 / 343.730 |

In Test 1, every lost probe was a late reply: the random delay was longer than the 1-second limit. In Test 3, no delay could exceed 1 second, so every lost probe was dropped by the server (sequence numbers 1, 2, 5, 8 and 10).

## Screenshots

**Two clients served at the same time**

![Server table and echo log](Screenshots/S3_server_table_echo.png)

**Dropped probe in Wireshark: `PING ali 1` has no matching `ECHO`**

![Dropped probe in Wireshark](Screenshots/S14_wireshark_drop.png)

<details>
<summary>All screenshots</summary>

| File | Shows |
|---|---|
| [S1](Screenshots/S1_compile.png) | Compilation |
| [S2](Screenshots/S2_join_welcome.png) | Clients connecting and receiving `WELCOME` |
| [S3](Screenshots/S3_server_table_echo.png) | Client table and echo log |
| [S4](Screenshots/S4_ali_ping_late.png) | Replies, timeouts and late replies |
| [S5](Screenshots/S5_ali_summary.png) | Summary for ali |
| [S6](Screenshots/S6_sara_summary.png) | Summary for sara |
| [S7](Screenshots/S7_list.png) | `list` command |
| [S8](Screenshots/S8_seq_continues.png) | Sequence numbers continuing from 21 |
| [S9](Screenshots/S9_error_unknown.png) | Reply to an unknown command |
| [S10](Screenshots/S10_left_bye.png) | Client removed after `BYE` |
| [S11](Screenshots/S11_left_inactive.png) | Client removed for inactivity |
| [S12](Screenshots/S12_no_loss_no_delay.png) | Test without loss or delay |
| [S13](Screenshots/S13_wireshark_ping_echo.png) | `ECHO ali 3` in Wireshark |
| [S14](Screenshots/S14_wireshark_drop.png) | Dropped `PING ali 1` in Wireshark |
| [S15](Screenshots/S15_server_drop.png) | Dropped probes in the server log |

</details>

## Inspecting the capture

Open `Codes/capture.pcap` in Wireshark and use this filter:

```text
udp.port == 49781
```
