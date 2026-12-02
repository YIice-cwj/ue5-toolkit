/**
 * @file LanBeaconBroadcaster.h
 * @brief 协调 UDP 通道、协议编解码器与房间发现表的局域网信标广播及发现控制器
 */

#pragma once

#include "CoreMinimal.h"
#include "LAN/LanBeaconTypes.h"
#include "LAN/LanRoomDiscoveryTable.h"
#include "LAN/LanUdpSocketChannel.h"
#include "Packet/NetPacketTypes.h"
#include "Serializer/JsonNetSerializer.h"
#include "Types/GameNetSessionTypes.h"

/**
 * @brief 局域网房间信标协议协调器（预缓存房主 JSON 负载、零重复反射与重入安全过期通知）
 */
class GAMENETSESSION_API FLanBeaconBroadcaster final {
public:
    static constexpr uint32 LAN_DISCOVERY_PROBE_MSG_ID = 0xFFFFFF10;
    static constexpr uint32 LAN_ROOM_ANNOUNCE_MSG_ID = 0xFFFFFF11;
    static constexpr int32 DEFAULT_BEACON_PORT = 15777;
    static constexpr uint32 MAX_BEACON_PAYLOAD_BYTES = 4096;
    static constexpr float DEFAULT_ROOM_EXPIRATION_SECONDS = 8.0f;
    static constexpr double DEFAULT_PROBE_REPLY_BURST = 2.0;
    static constexpr double DEFAULT_PROBE_REPLY_REFILL_PER_SECOND = 4.0;
    static constexpr int32 MAX_TRACKED_PROBE_SOURCES = 256;

private:
    static constexpr int32 MAX_PUMP_DATAGRAMS_PER_TICK = 64;
    static constexpr double PROBE_SOURCE_IDLE_EVICT_SECONDS = 10.0;

    struct FProbeRateLimitBucket {
        double Tokens{DEFAULT_PROBE_REPLY_BURST};
        double LastRefillSeconds{0.0};
    };

public:
    /**
     * @brief 构造局域网信标广播器
     * @param InRoomExpirationSeconds 发现端房间无响应过期剔除阈值（秒）
     */
    explicit FLanBeaconBroadcaster(float InRoomExpirationSeconds = DEFAULT_ROOM_EXPIRATION_SECONDS) noexcept;

    /**
     * @brief 析构时自动停止并释放 UDP 通道
     */
    ~FLanBeaconBroadcaster();

    FLanBeaconBroadcaster(const FLanBeaconBroadcaster&) = delete;
    FLanBeaconBroadcaster& operator=(const FLanBeaconBroadcaster&) = delete;
    FLanBeaconBroadcaster(FLanBeaconBroadcaster&&) = delete;
    FLanBeaconBroadcaster& operator=(FLanBeaconBroadcaster&&) = delete;

    /**
     * @brief 以房主身份启动 UDP 监听信标，自动预编码房间负载并应答局域网探测请求
     * @param InHostedRoom 房间描述元数据（RoomId 为空时自动生成唯一 GUID）
     * @param BindPort 绑定的本地 UDP 端口（传 0 由操作系统分配空闲端口）
     * @param BindIp 绑定的本地网卡地址（默认 0.0.0.0）
     * @return 通道打开且房间负载编码合法返回 true
     */
    bool StartHosting(
        const FGameNetRoomDescriptor& InHostedRoom,
        int32 BindPort = DEFAULT_BEACON_PORT,
        const FString& BindIp = TEXT("0.0.0.0")
    );

    /**
     * @brief 原子校验并动态刷新房主广播的房间元数据及预编码缓存（校验失败或超限时保留原有效状态）
     * @param UpdatedRoom 最新房间描述信息
     * @return 校验且编码合规并提交成功返回 true，否则保持原房间状态不变并返回 false
     */
    bool UpdateHostedRoom(const FGameNetRoomDescriptor& UpdatedRoom);

    /**
     * @brief 以客户端搜索者身份启动非阻塞 UDP 发现端口
     * @param BindPort 绑定的本地 UDP 端口（默认 0 自动分配临时端口）
     * @param BindIp 绑定的本地网卡地址（默认 0.0.0.0）
     * @return 通道打开成功返回 true
     */
    bool StartDiscovery(int32 BindPort = 0, const FString& BindIp = TEXT("0.0.0.0"));

    /**
     * @brief 关闭 UDP 通道并重置发现表、房主缓存与工作角色
     */
    void Stop();

    /**
     * @brief 向局域网广播地址或指定单播地址发送房间探测报文
     * @param TargetEndpoint 目标 UDP 地址与端口
     * @return 数据报发送成功返回 true
     */
    bool SendDiscoveryProbe(const FGameNetLanEndpoint& TargetEndpoint = FGameNetLanEndpoint{});

    /**
     * @brief 房主主动向目标地址推送一次房间宣告数据报（直接复用预编码 JSON 负载）
     * @param TargetEndpoint 目标 UDP 地址与端口
     * @return 数据报发送成功返回 true
     */
    bool BroadcastAnnouncement(const FGameNetLanEndpoint& TargetEndpoint = FGameNetLanEndpoint{});

    /**
     * @brief 事件驱动等待底层 UDP 通道可读就绪
     * @param MaxWaitSeconds 最大等待秒数上限
     * @return 超时前检测到可读数据报到达返回 true
     */
    bool WaitForIncomingData(double MaxWaitSeconds) const;

    /**
     * @brief 非阻塞轮询接收缓冲队列、应答探测请求并清理过期房间（重入安全）
     * @param DeltaTimeSeconds 距离上一帧的秒数增量
     */
    void Tick(float DeltaTimeSeconds);

    /**
     * @brief 查询当前信标所处工作角色
     * @return 局域网信标角色枚举
     */
    [[nodiscard]] EGameNetLanRole GetRole() const noexcept {
        return Role;
    }

    /**
     * @brief 查询信标当前是否处于活跃已绑定状态
     * @return 活跃返回 true
     */
    [[nodiscard]] bool IsActive() const noexcept {
        return Role != EGameNetLanRole::Inactive && SocketChannel.IsOpen();
    }

    /**
     * @brief 获取底层 UDP 通道实际绑定的本地端口号
     * @return 实际绑定端口号；未启动时返回 0
     */
    [[nodiscard]] int32 GetBoundPort() const noexcept {
        return SocketChannel.GetBoundPort();
    }

    /**
     * @brief 获取当前房主正在广播的房间元数据
     * @return 房主房间描述符常引用
     */
    [[nodiscard]] const FGameNetRoomDescriptor& GetHostedRoom() const noexcept {
        return HostedRoom;
    }

    /**
     * @brief 获取当前所有未过期的已发现局域网房间快照并就地写入外部复用数组
     * @param OutRooms 目标接收数组
     */
    void GetDiscoveredRooms(TArray<FGameNetRoomDescriptor>& OutRooms) const {
        DiscoveryTable.GetRoomsSnapshot(OutRooms);
    }

    /**
     * @brief 房间首次发现或元数据刷新事件广播
     * @return 多播委托引用
     */
    FOnLanRoomDiscovered& OnRoomDiscovered() noexcept {
        return RoomDiscoveredDelegate;
    }

    /**
     * @brief 房间超时失联剔除事件广播
     * @return 多播委托引用
     */
    FOnLanRoomExpired& OnRoomExpired() noexcept {
        return RoomExpiredDelegate;
    }

    /**
     * @brief 获取当前被限频追踪的探测来源 IP 桶数量（严格受 MAX_TRACKED_PROBE_SOURCES 上限约束）
     * @return 活跃来源桶数
     */
    [[nodiscard]] int32 GetTrackedProbeSourceCount() const noexcept {
        return ProbeRateLimitBuckets.Num();
    }

#if WITH_AUTOMATION_TESTS
    /**
     * @brief 自动化测试入口：按指定来源 IP 消费探测应答令牌以确定性验证限频与 256 桶淘汰逻辑
     * @param SenderIp 模拟探测来源 IP
     * @return 允许应答返回 true，触发限频返回 false
     */
    bool TestTryConsumeProbeReplyToken(const FString& SenderIp) {
        return TryConsumeProbeReplyToken(SenderIp);
    }
#endif

private:
    /**
     * @brief 校验房主广播房间描述符的核心业务字段合法性
     * @param Room 待校验的房间描述符
     * @return 合法返回 true
     */
    [[nodiscard]] static bool ValidateHostedRoom(const FGameNetRoomDescriptor& Room) noexcept;

    /**
     * @brief 将指定房间描述符编码为紧凑 UTF-8 JSON 并校验不超过 MAX_BEACON_PAYLOAD_BYTES（不破坏现有成员缓存）
     * @param Room 待编码的房间描述符
     * @param OutPayload 编码成功时写入的目标字节数组（失败时保持清空）
     * @return 编码成功且长度合规返回 true
     */
    bool EncodeHostedRoomPayload(const FGameNetRoomDescriptor& Room, TArray<uint8>& OutPayload) const;

    /**
     * @brief 使用缓存的房主 JSON 负载组装宣告帧并发送至目标端点
     * @param SequenceId 报文头序列号（主动广播为 0，应答探测为回显序号）
     * @param TargetIp 目标 IPv4 字符串
     * @param TargetPort 目标 UDP 端口
     * @return 发送成功返回 true
     */
    bool SendAnnouncementFrame(uint32 SequenceId, const FString& TargetIp, int32 TargetPort);

    /**
     * @brief 非阻塞排空当前 UDP 通道中的所有到达数据报并逐帧派发
     */
    void PumpIncomingDatagrams();

    /**
     * @brief 校验并按当前角色派发单帧已接收的 UDP 数据报
     * @param Datagram 接收到的原始数据报与发送方地址
     */
    void ProcessReceivedDatagram(const FLanReceivedDatagram& Datagram);

    /**
     * @brief 按来源 IP 执行有界令牌桶探测应答限频，遏制伪造源 UDP 反射放大与内存洪泛
     * @param SenderIp 探测数据报发送方 IPv4 字符串
     * @return 仍有可用令牌并放行应答返回 true，超出限频返回 false
     */
    [[nodiscard]] bool TryConsumeProbeReplyToken(const FString& SenderIp);

    /**
     * @brief 客户端处理房主宣告负载并同步更新发现缓存表与事件委托
     * @param AnnounceHeader 宣告报文头
     * @param Payload UTF-8 JSON 负载切片
     * @param SenderIp 房主来源 IP
     */
    void HandleAnnouncementPayload(
        const FNetPacketHeader& AnnounceHeader,
        TConstArrayView<uint8> Payload,
        const FString& SenderIp
    );

private:
    FLanUdpSocketChannel SocketChannel;
    FLanRoomDiscoveryTable DiscoveryTable;
    FJsonNetSerializer JsonSerializer{false};
    EGameNetLanRole Role{EGameNetLanRole::Inactive};
    FGameNetRoomDescriptor HostedRoom;
    double MonotonicClockSeconds{0.0};
    TMap<FString, FProbeRateLimitBucket> ProbeRateLimitBuckets;
    TArray<uint8> SendScratchBuffer;
    TArray<uint8> CachedHostedRoomPayload;
    FLanReceivedDatagram ReceivedDatagramScratch;
    FGameNetRoomDescriptor DecodedRoomScratch;
    FOnLanRoomDiscovered RoomDiscoveredDelegate;
    FOnLanRoomExpired RoomExpiredDelegate;
};
