#pragma once
#include "common.hpp"

namespace enc {

enum class PacketType : uint8_t {
    Connect = 1, Accept, Input, State, Command, Ping, Pong, Disconnect, Query, Info
};

struct NetPlayerState {
    int id = 0;
    Vec3 pos{0}, vel{0};
    float yaw = 0, pitch = 0;
    int activeSlot = 0, stance = 0;
    uint32_t weaponHash = 0;
    char name[24] = {};
};

struct NetInput {
    uint32_t buttons = 0;
    float yaw = 0, pitch = 0;
};

struct Packet {
    PacketType type = PacketType::Ping;
    uint32_t seq = 0;
    std::vector<uint8_t> payload;
};

class UdpSocket {
public:
    bool open(uint16_t port, bool broadcast = false);
    void close();
    bool send(const void* data, size_t len, const std::string& host, uint16_t port);
    int recv(void* buf, size_t maxLen, std::string& fromHost, uint16_t& fromPort); // non-blocking, 0 if no data
    bool valid() const { return fd_ != -1; }
private:
    int fd_ = -1;
};

class NetServer {
public:
    bool start(uint16_t port = 27015);
    void stop();
    void pump();      // receive packets, update clients
    void broadcastState(const std::vector<NetPlayerState>& states);
    size_t clientCount() const { return clients_.size(); }
    uint16_t port() const { return port_; }
    void setMapName(const std::string& m) { mapName_ = m; }
    const std::string& mapName() const { return mapName_; }
private:
    UdpSocket sock_;
    uint16_t port_ = 27015;
    std::string mapName_ = "proving_ground";
    struct Client { std::string host; uint16_t port; int id; float lastSeen; };
    std::vector<Client> clients_;
    int nextId_ = 1;
    uint32_t seq_ = 0;
};

class NetClient {
public:
    bool connectTo(const std::string& host, uint16_t port = 27015);
    void disconnect();
    void pump();
    void sendInput(const NetInput& in);
    void sendCommand(const std::string& cmd);
    bool connected() const { return connected_; }
    int localId() const { return localId_; }
    const std::vector<NetPlayerState>& remoteStates() const { return states_; }
    std::string lastError;
private:
    UdpSocket sock_;
    std::string host_;
    uint16_t port_ = 27015;
    bool connected_ = false;
    int localId_ = 0;
    uint32_t seq_ = 0;
    std::vector<NetPlayerState> states_;
};

// wrap / unwrap packet into [magic 'ENC1'][type][seq:u32][len:u32][payload]
std::vector<uint8_t> encode(const Packet& p);
bool decode(const std::vector<uint8_t>& raw, Packet& p);

} // namespace enc
