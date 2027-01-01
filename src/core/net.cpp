#include "net.hpp"
#include "log.hpp"
#include <cstring>
#include <chrono>

#if defined(_WIN32)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #pragma comment(lib, "ws2_32.lib")
  static void netInit() { static bool done=false; if(!done){ WSADATA w; WSAStartup(MAKEWORD(2,2),&w); done=true; } }
  using socklen_t_ = int;
  static constexpr int NET_ERR = SOCKET_ERROR;
#else
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  #include <fcntl.h>
  #include <errno.h>
  static void netInit() {}
  using socklen_t_ = socklen_t;
  static constexpr int NET_ERR = -1;
#endif

namespace enc {

// Monotonic seconds for client timeout bookkeeping.
static float nowSec() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
}

bool UdpSocket::open(uint16_t port, bool broadcast) {
    netInit();
    fd_ = int(::socket(AF_INET, SOCK_DGRAM, 0));
    if (fd_ < 0) return false;
    if (broadcast) {
        int one = 1;
        setsockopt(fd_, SOL_SOCKET, SO_BROADCAST, (const char*)&one, sizeof(one));
    }
    int one = 1;
    setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(fd_, (sockaddr*)&addr, sizeof(addr)) == NET_ERR) {
        LOGS_E("net", "UDP bind failed on port " + std::to_string(port));
        close(); return false;
    }
#if !defined(_WIN32)
    fcntl(fd_, F_SETFL, O_NONBLOCK);
#else
    u_long mode = 1; ioctlsocket(fd_, FIONBIO, &mode);
#endif
    return true;
}

void UdpSocket::close() {
    if (fd_ >= 0) {
#if defined(_WIN32)
        closesocket(fd_);
#else
        ::close(fd_);
#endif
        fd_ = -1;
    }
}

bool UdpSocket::send(const void* data, size_t len, const std::string& host, uint16_t port) {
    if (fd_ < 0) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
#if defined(_WIN32)
    inet_pton(AF_INET, host.c_str(), &addr.sin_addr);
#else
    if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) return false;
#endif
    return ::sendto(fd_, (const char*)data, int(len), 0, (sockaddr*)&addr, sizeof(addr)) == int(len);
}

int UdpSocket::recv(void* buf, size_t maxLen, std::string& fromHost, uint16_t& fromPort) {
    if (fd_ < 0) return 0;
    sockaddr_in from{}; socklen_t_ flen = sizeof(from);
    int n = int(::recvfrom(fd_, (char*)buf, int(maxLen), 0, (sockaddr*)&from, &flen));
    if (n <= 0) return 0;
    char ip[64] = {};
    inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
    fromHost = ip;
    fromPort = ntohs(from.sin_port);
    return n;
}

std::vector<uint8_t> encode(const Packet& p) {
    std::vector<uint8_t> out;
    const char* magic = "ENC1";
    out.insert(out.end(), magic, magic + 4);
    out.push_back(uint8_t(p.type));
    for (int i = 0; i < 4; ++i) out.push_back((p.seq >> (i*8)) & 255);
    uint32_t n = uint32_t(p.payload.size());
    for (int i = 0; i < 4; ++i) out.push_back((n >> (i*8)) & 255);
    out.insert(out.end(), p.payload.begin(), p.payload.end());
    return out;
}

bool decode(const std::vector<uint8_t>& raw, Packet& p) {
    if (raw.size() < 13 || std::memcmp(raw.data(), "ENC1", 4) != 0) return false;
    p.type = PacketType(raw[4]);
    p.seq = 0; uint32_t n = 0;
    for (int i = 0; i < 4; ++i) { p.seq |= uint32_t(raw[5+i]) << (i*8); n |= uint32_t(raw[9+i]) << (i*8); }
    if (raw.size() < 13 + n) return false;
    p.payload.assign(raw.begin() + 13, raw.begin() + 13 + n);
    return true;
}

bool NetServer::start(uint16_t port) {
    port_ = port;
    if (!sock_.open(port, true)) return false;
    LOGS_I("net", "server listening on UDP port " + std::to_string(port));
    return true;
}
void NetServer::stop() { sock_.close(); clients_.clear(); }

void NetServer::pump() {
    uint8_t buf[2048];
    std::string host; uint16_t port = 0;
    int n = 0;
    while ((n = sock_.recv(buf, sizeof(buf), host, port)) > 0) {
        std::vector<uint8_t> raw(buf, buf + n);
        Packet p;
        if (!decode(raw, p)) continue;
        auto reply = [&](PacketType type, const std::vector<uint8_t>& payload = {}) {
            Packet r; r.type = type; r.seq = ++seq_; r.payload = payload;
            auto w = encode(r);
            sock_.send(w.data(), w.size(), host, port);
        };
        if (p.type == PacketType::Query) {
            std::vector<uint8_t> info;
            std::string text = "ENCOMBAT|" + mapName_ + "|" + std::to_string(clients_.size());
            info.assign(text.begin(), text.end());
            reply(PacketType::Info, info);
            continue;
        }
        int cid = -1;
        for (auto& c : clients_) if (c.host == host && c.port == port) { cid = c.id; c.lastSeen = nowSec(); break; }
        if (p.type == PacketType::Connect) {
            if (cid < 0) {
                // sv_maxclients: refuse new connections once the server is full.
                if (int(clients_.size()) >= maxClients_) {
                    ++refused_;
                    LOGW_C("net", "refused " + host + ":" + std::to_string(port) + " (server full: " +
                           std::to_string(clients_.size()) + "/" + std::to_string(maxClients_) + ")");
                    continue;
                }
                cid = nextId_++;
                clients_.push_back({host, port, cid, nowSec()});
            }
            std::vector<uint8_t> payload = {uint8_t(cid)};
            reply(PacketType::Accept, payload);
            LOGS_I("net", "client connected " + host + ":" + std::to_string(port) + " id=" + std::to_string(cid));
        } else if (p.type == PacketType::Disconnect) {
            clients_.erase(std::remove_if(clients_.begin(), clients_.end(), [&](auto& c){ return c.host==host && c.port==port; }), clients_.end());
        } else if (p.type == PacketType::Ping) {
            reply(PacketType::Pong);
        } else if (p.type == PacketType::Command && cid > 0) {
            std::string cmd(p.payload.begin(), p.payload.end());
            LOGS_I("net", "client " + std::to_string(cid) + " cmd: " + cmd);
        }
    }
}

void NetServer::broadcastState(const std::vector<NetPlayerState>& states) {
    ++broadcasts_;
    // net_timeout: drop clients that have not been heard from for too long.
    {
        const float now = nowSec();
        clients_.erase(std::remove_if(clients_.begin(), clients_.end(),
            [&](const Client& c) { return now - c.lastSeen > timeout_; }), clients_.end());
    }
    Packet p; p.type = PacketType::State; p.seq = ++seq_;
    size_t count = 0;
    p.payload.push_back(0);   // patched with the number of states that fit
    for (auto& s : states) {
        // net_maxpacket: stop adding states once the packet would exceed the limit
        // (13 bytes of ENC1 header + payload).
        if (13 + p.payload.size() + sizeof(NetPlayerState) > maxPacket_ && count > 0) break;
        const uint8_t* b = (const uint8_t*)&s;
        p.payload.insert(p.payload.end(), b, b + sizeof(NetPlayerState));
        ++count;
    }
    p.payload[0] = uint8_t(count);
    auto wire = encode(p);
    lastBroadcastBytes_ = wire.size();
    for (auto& c : clients_) sock_.send(wire.data(), wire.size(), c.host, c.port);
}

bool NetClient::connectTo(const std::string& host, uint16_t port) {
    host_ = host; port_ = port;
    if (!sock_.open(0, false)) return false;
    Packet p; p.type = PacketType::Connect; p.seq = ++seq_;
    auto wire = encode(p);
    sock_.send(wire.data(), wire.size(), host_, port_);
    connected_ = true;
    LOGC_I("net", "connecting to " + host + ":" + std::to_string(port));
    return true;
}
void NetClient::disconnect() {
    if (connected_) {
        Packet p; p.type = PacketType::Disconnect;
        auto wire = encode(p);
        sock_.send(wire.data(), wire.size(), host_, port_);
    }
    connected_ = false; sock_.close();
}
void NetClient::pump() {
    uint8_t buf[4096]; std::string host; uint16_t port = 0;
    int n = 0;
    while ((n = sock_.recv(buf, sizeof(buf), host, port)) > 0) {
        std::vector<uint8_t> raw(buf, buf + n);
        Packet p;
        if (!decode(raw, p)) continue;
        if (p.type == PacketType::Accept && p.payload.size() >= 1) {
            localId_ = p.payload[0];
            LOGC_I("net", "server accepted, local id=" + std::to_string(localId_));
        } else if (p.type == PacketType::State) {
            states_.clear();
            if (p.payload.size() >= 1) {
                int count = p.payload[0];
                size_t off = 1;
                for (int i = 0; i < count && off + sizeof(NetPlayerState) <= p.payload.size(); ++i) {
                    NetPlayerState s;
                    std::memcpy(&s, p.payload.data() + off, sizeof(NetPlayerState));
                    states_.push_back(s);
                    off += sizeof(NetPlayerState);
                }
            }
        }
    }
}
void NetClient::sendInput(const NetInput& in) {
    if (!connected_) return;
    Packet p; p.type = PacketType::Input;
    const uint8_t* b = (const uint8_t*)&in;
    p.payload.assign(b, b + sizeof(NetInput));
    auto wire = encode(p);
    sock_.send(wire.data(), wire.size(), host_, port_);
}
void NetClient::sendCommand(const std::string& cmd) {
    if (!connected_) return;
    Packet p; p.type = PacketType::Command;
    p.payload.assign(cmd.begin(), cmd.end());
    auto wire = encode(p);
    sock_.send(wire.data(), wire.size(), host_, port_);
}

} // namespace enc
