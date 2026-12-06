/**
 * @file GameNetServiceSubsystemTest.cpp
 * @brief 业务网络门面子系统（UGameNetServiceSubsystem）端到端编排、重入安全、取消令牌、故障恢复与协程测试
 */

#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"

#if WITH_AUTOMATION_TESTS

#include "Async/Async.h"
#include "Async/FCancellationTokenSource.h"
#include "Async/FGameCoroAwaiters.h"
#include "Async/FGameThreadTaskRunner.h"
#include "Async/TGameCoroTask.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Message/GameNetworkMessageTypes.h"
#include "Message/GameplayMessageSubsystem.h"
#include "Remote/GameRemoteLogTypes.h"
#include "Serializer/JsonNetSerializer.h"
#include "Serializer/MemoryArchiveNetSerializer.h"
#include "System/GameNetServiceSubsystem.h"
#include "Tests/GameNetCoreTestTypes.h"
#include "Transport/MockNetTransport.h"
#include "Transport/WebSocketNetTransport.h"
#include "Types/NetErrorCodes.h"

namespace {

/**
 * @brief 验证 RequestStructAsync 协程门面的购买测试协程
 * @param NetService 网络服务门面子系统引用
 * @param ShopItemId 购买商品 ID
 * @param BuyCount 购买数量
 * @param TimeoutSeconds 超时秒数
 * @param Token 可选协同取消令牌
 * @param OutResult 输出网络请求结果枚举
 * @param OutRemainingGold 输出购买后剩余金币
 * @return 异步协程任务句柄
 */
TGameCoroTask<int32> RunCoroPurchaseRpc(
    UGameNetServiceSubsystem& NetService,
    int32 ShopItemId,
    int32 BuyCount,
    float TimeoutSeconds,
    FCancellationToken Token,
    ENetRequestResult& OutResult,
    int32& OutRemainingGold
) {
    FGameNetTestPurchaseReq Req;
    Req.ShopItemId = ShopItemId;
    Req.BuyCount = BuyCount;
    Req.CouponToken = TEXT("CORO");

    const TGameResult<FGameNetTestPurchaseRsp, ENetRequestResult> Result =
        co_await NetService.RequestStructAsync<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
            5001,
            5002,
            Req,
            TimeoutSeconds,
            MoveTemp(Token)
        );

    if (Result.IsSuccess()) {
        OutResult = ENetRequestResult::Success;
        OutRemainingGold = Result.GetValue().RemainingGold;
    } else {
        OutResult = Result.GetError();
        OutRemainingGold = -1;
    }
    co_return OutRemainingGold;
}

/**
 * @brief 验证协程绑定宿主销毁后自动熔断自毁的测试协程
 * @param NetService 网络服务门面子系统引用
 * @param ContextObject 绑定宿主对象指针
 * @param OutPostAwaitExecuted 是否执行了挂起点之后的逻辑
 * @return 异步协程任务句柄
 */
TGameCoroTask<void> RunCoroGuardedPurchaseRpc(
    UGameNetServiceSubsystem& NetService,
    UObject* ContextObject,
    bool& OutPostAwaitExecuted
) {
    co_await Game::Coro::BindContext(ContextObject);
    FGameNetTestPurchaseReq Req;
    Req.ShopItemId = 77;
    Req.BuyCount = 1;
    Req.CouponToken = TEXT("GUARD");

    (void)co_await NetService.RequestStructAsync<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001,
        5002,
        Req,
        5.0f
    );

    OutPostAwaitExecuted = true;
    co_return;
}

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetServiceSubsystemEndToEndTest,
    "Game.Net.Service.SubsystemEndToEnd",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证子系统 GetPtr 跨同级解析、重入 SendStruct 防写坏、RPC 全结果分支、协同取消、心跳超时与重连耗尽闭环
 * @param Parameters 自动化测试参数
 * @return 测试是否全部通过
 */
bool FGameNetServiceSubsystemEndToEndTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
    GameInstance->InitializeStandalone(FName(TEXT("GameNetServiceSubsystemTestWorld")));

    UGameNetServiceSubsystem& NetService = UGameNetServiceSubsystem::Get(GameInstance);
    UGameplayMessageSubsystem& MessageBus = UGameplayMessageSubsystem::Get(GameInstance->GetWorld());
    TestEqual(
        TEXT("通过 World 与 GameInstance 解析同一个网络子系统实例"),
        UGameNetServiceSubsystem::GetPtr(GameInstance->GetWorld()),
        &NetService
    );
    TestEqual(
        TEXT("通过同级 UGameInstanceSubsystem（如 MessageBus）安全解析到同一个网络子系统"),
        UGameNetServiceSubsystem::GetPtr(&MessageBus),
        &NetService
    );
    TestNull(TEXT("空上下文指针安全返回 nullptr"), UGameNetServiceSubsystem::GetPtr(nullptr));

    const TSharedRef<FMockNetTransport> MockTransport = MakeShared<FMockNetTransport>();
    NetService.SetTransport(MockTransport);
    NetService.SetTransport(MockTransport);
    TestEqual(
        TEXT("GetTransport 返回已注入的传输实例"),
        NetService.GetTransport().Get(),
        static_cast<INetTransport*>(&MockTransport.Get())
    );

    TArray<FGameNetStateMessage> BusStateChanges;
    TArray<FGameNetInboundMessage> BusInboundMessages;
    FGameplayMessageListenerHandle StateBusHandle = MessageBus.RegisterListener<FGameNetStateMessage>(
        TAG_Game_Net_StateChanged,
        [&BusStateChanges](const FGameNetStateMessage& Msg) {
            BusStateChanges.Add(Msg);
        }
    );
    FGameplayMessageListenerHandle InboundBusHandle = MessageBus.RegisterListener<FGameNetInboundMessage>(
        TAG_Game_Net_Inbound,
        [&BusInboundMessages](const FGameNetInboundMessage& Msg) {
            BusInboundMessages.Add(Msg);
        }
    );

    ENetRequestResult DisconnectedRpcResult = ENetRequestResult::Success;
    const FGameNetTestPurchaseReq DummyReq;
    const TGameStatusResult<uint32> DisconnectedSendRes =
        NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
            5001,
            5002,
            DummyReq,
            5.0f,
            [&DisconnectedRpcResult](ENetRequestResult Result, const FGameNetTestPurchaseRsp*) {
                DisconnectedRpcResult = Result;
            }
        );
    TestTrue(TEXT("未连接时 SendStructRequest 返回失败态"), DisconnectedSendRes.IsFailure());
    TestEqual(TEXT("未连接错误归属为 Game::ModuleId::Net"), DisconnectedSendRes.GetError().ModuleId, Game::ModuleId::Net);
    TestEqual(TEXT("未连接回调收到 SendFailed"), DisconnectedRpcResult, ENetRequestResult::SendFailed);

    MockTransport->RegisterMockHandler(
        NET_MSG_HEARTBEAT_PING,
        NET_MSG_HEARTBEAT_PONG,
        [](const FNetPacketHeader&, TConstArrayView<uint8>) -> TOptional<TArray<uint8>> {
            return TArray<uint8>{};
        }
    );

    MockTransport->RegisterMockHandler(
        5001,
        5002,
        [&NetService](const FNetPacketHeader&, TConstArrayView<uint8> ReqBytes) -> TOptional<TArray<uint8>> {
            const TGameStatusResult<FGameNetTestPurchaseReq> Req =
                NetService.GetSerializer()->DeserializeStruct<FGameNetTestPurchaseReq>(ReqBytes);
            if (Req.IsFailure()) {
                return NullOpt;
            }
            if (Req.GetValue().CouponToken == TEXT("CORRUPT_RSP")) {
                const ANSICHAR BadBytes[] = "{broken_json";
                return TArray<uint8>(reinterpret_cast<const uint8*>(BadBytes), sizeof(BadBytes) - 1);
            }
            if (Req.GetValue().CouponToken == TEXT("DROP")) {
                return NullOpt;
            }
            FGameNetTestPurchaseRsp Rsp;
            Rsp.bSuccess = true;
            Rsp.RemainingGold = 10000 - Req.GetValue().BuyCount * 250;
            Rsp.DiscountRate = 0.9f;
            Rsp.ReceiptMessage = FString::Printf(TEXT("Item_%d_OK"), Req.GetValue().ShopItemId);
            Rsp.GrantedSerialNumbers = {701, 702};
            Rsp.BonusItem.ItemCode = FName(TEXT("BonusGem"));
            Rsp.BonusItem.Quantity = Req.GetValue().BuyCount;
            const TGameStatusResult<TArray<uint8>> EncodedRsp = NetService.GetSerializer()->SerializeStruct(Rsp);
            return EncodedRsp.IsSuccess() ? EncodedRsp.GetValue() : TOptional<TArray<uint8>>{};
        }
    );

    FNetHeartbeatConfig FastHeartbeat;
    FastHeartbeat.bEnabled = true;
    FastHeartbeat.IntervalSeconds = 2.0f;
    FastHeartbeat.TimeoutSeconds = 6.0f;
    NetService.SetHeartbeatConfig(FastHeartbeat);

    FNetReconnectConfig FastReconnect;
    FastReconnect.bEnableAutoReconnect = true;
    FastReconnect.BaseDelaySeconds = 1.0f;
    FastReconnect.MaxDelaySeconds = 4.0f;
    FastReconnect.MaxRetryAttempts = 2;
    FastReconnect.JitterRatio = 0.0f;
    NetService.SetReconnectConfig(FastReconnect, 7ULL);

    TestTrue(TEXT("单机模式下使用统一 Connect 接口连接本地虚拟端点"), NetService.Connect(TEXT("mock://standalone")));
    TestFalse(TEXT("已连接状态下重复 Connect 返回 false 且不破坏现有连接"), NetService.Connect(TEXT("mock://hijack")));
    TestTrue(TEXT("子系统保持已连接"), NetService.IsConnected());
    TestTrue(
        TEXT("消息总线收到已连接通知且状态枚举为 Connected"),
        !BusStateChanges.IsEmpty() && BusStateChanges.Last().ConnectionState == ENetConnectionState::Connected
    );

    int32 ReentrantInnerCapturedId = 0;
    int32 ReentrantOuterCapturedId = 0;
    MockTransport->RegisterMockHandler(
        5090,
        0,
        [&NetService, &ReentrantOuterCapturedId](const FNetPacketHeader&, TConstArrayView<uint8> OuterBytes) -> TOptional<TArray<uint8>> {
            FGameNetTestPurchaseReq InnerReq;
            InnerReq.ShopItemId = 4321;
            (void)NetService.SendStruct(5091, InnerReq);
            const TGameStatusResult<FGameNetTestPurchaseReq> OuterDecoded =
                NetService.GetSerializer()->DeserializeStruct<FGameNetTestPurchaseReq>(OuterBytes);
            if (OuterDecoded.IsSuccess()) {
                ReentrantOuterCapturedId = OuterDecoded.GetValue().ShopItemId;
            }
            return NullOpt;
        }
    );
    MockTransport->RegisterMockHandler(
        5091,
        0,
        [&NetService, &ReentrantInnerCapturedId](const FNetPacketHeader&, TConstArrayView<uint8> InnerBytes) -> TOptional<TArray<uint8>> {
            const TGameStatusResult<FGameNetTestPurchaseReq> InnerDecoded =
                NetService.GetSerializer()->DeserializeStruct<FGameNetTestPurchaseReq>(InnerBytes);
            if (InnerDecoded.IsSuccess()) {
                ReentrantInnerCapturedId = InnerDecoded.GetValue().ShopItemId;
            }
            return NullOpt;
        }
    );
    FGameNetTestPurchaseReq OuterSendReq;
    OuterSendReq.ShopItemId = 1234;
    TestTrue(TEXT("重入 SendStruct 发送成功"), NetService.SendStruct(5090, OuterSendReq).IsSuccess());
    TestEqual(TEXT("内层重入发包内容完整为 4321"), ReentrantInnerCapturedId, 4321);
    TestEqual(TEXT("外层正在读取的 SendScratchBuffer 未被重入覆写，保持 1234"), ReentrantOuterCapturedId, 1234);

    int32 RemoteLogHits = 0;
    FGameRemoteLogEntry CapturedRemoteLog;
    MockTransport->RegisterMockHandler(
        NET_MSG_REMOTE_LOG,
        0,
        [&RemoteLogHits, &CapturedRemoteLog, &NetService](
            [[maybe_unused]] const FNetPacketHeader& Header,
            TConstArrayView<uint8> Payload
        ) -> TOptional<TArray<uint8>> {
            ++RemoteLogHits;
            const TGameStatusResult<FGameRemoteLogEntry> Deserialized =
                NetService.GetSerializer()->DeserializeStruct<FGameRemoteLogEntry>(Payload);
            if (Deserialized.IsSuccess()) {
                CapturedRemoteLog = Deserialized.GetValue();
            }
            return NullOpt;
        }
    );

    TestTrue(TEXT("默认开启远程日志自动转送"), NetService.IsRemoteLogForwardingEnabled());
    const int32 SentBeforeLog = MockTransport->GetSentPacketCount();
    const FGameRemoteLogEntry OutboundLogEntry(
        FName(TEXT("LogNetAudit")),
        static_cast<uint8>(ELogVerbosity::Error),
        TEXT("AuditRemoteAlert"),
        777.0,
        123
    );
    (void)MessageBus.BroadcastMessage(TAG_Game_Log_Remote, OutboundLogEntry);
    TestEqual(TEXT("Mock 路由应捕获 1 次远程日志"), RemoteLogHits, 1);
    TestEqual(TEXT("发送上行包计数递增 1"), MockTransport->GetSentPacketCount(), SentBeforeLog + 1);
    TestEqual(TEXT("反序列化分类断言"), CapturedRemoteLog.Category, FName(TEXT("LogNetAudit")));
    TestEqual(TEXT("反序列化正文断言"), CapturedRemoteLog.Message, FString(TEXT("AuditRemoteAlert")));

    NetService.SetRemoteLogForwardingEnabled(false);
    (void)MessageBus.BroadcastMessage(TAG_Game_Log_Remote, OutboundLogEntry);
    TestEqual(TEXT("转送关闭后捕获次数不应增加"), RemoteLogHits, 1);
    NetService.SetRemoteLogForwardingEnabled(true);

    FGameNetTestPurchaseReq PurchaseReq;
    PurchaseReq.ShopItemId = 99;
    PurchaseReq.BuyCount = 2;
    PurchaseReq.CouponToken = TEXT("VIP90");

    ENetRequestResult RpcStatus = ENetRequestResult::SendFailed;
    FGameNetTestPurchaseRsp CapturedRsp;
    const TGameStatusResult<uint32> AssignedSeq = NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001,
        5002,
        PurchaseReq,
        5.0f,
        [&RpcStatus, &CapturedRsp](ENetRequestResult Result, const FGameNetTestPurchaseRsp* ResponsePtr) {
            RpcStatus = Result;
            if (ResponsePtr != nullptr) {
                CapturedRsp = *ResponsePtr;
            }
        }
    );
    TestTrue(TEXT("成功分配非零异步请求序列号"), AssignedSeq.IsSuccess() && AssignedSeq.GetValue() > 0);
    NetService.Tick(0.05f);
    TestEqual(TEXT("单机无 Socket 下完整跑通异步购买请求"), RpcStatus, ENetRequestResult::Success);
    TestEqual(TEXT("扣款后金币余额计算精确为 9500"), CapturedRsp.RemainingGold, 9500);
    TestEqual(TEXT("下行报文同步桥接广播至消息总线"), BusInboundMessages.Num(), 1);

    FGameNetTestPurchaseReq CorruptReq = PurchaseReq;
    CorruptReq.CouponToken = TEXT("CORRUPT_RSP");
    ENetRequestResult DeserializeErrStatus = ENetRequestResult::Success;
    (void)NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001,
        5002,
        CorruptReq,
        5.0f,
        [&DeserializeErrStatus](ENetRequestResult Result, const FGameNetTestPurchaseRsp*) {
            DeserializeErrStatus = Result;
        }
    );
    NetService.Tick(0.05f);
    TestEqual(TEXT("损坏响应负载精确触发 DeserializeFailed"), DeserializeErrStatus, ENetRequestResult::DeserializeFailed);

    FGameNetTestPurchaseReq DropReq = PurchaseReq;
    DropReq.CouponToken = TEXT("DROP");
    FCancellationTokenSource CancelSource;
    ENetRequestResult CancelledRpcStatus = ENetRequestResult::Success;
    (void)NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001,
        5002,
        DropReq,
        5.0f,
        [&CancelledRpcStatus](ENetRequestResult Result, const FGameNetTestPurchaseRsp*) {
            CancelledRpcStatus = Result;
        },
        CancelSource.GetToken()
    );
    CancelSource.Cancel();
    TestEqual(TEXT("FCancellationToken 触发取消后请求立即结算为 Cancelled"), CancelledRpcStatus, ENetRequestResult::Cancelled);

    FCancellationTokenSource MidSendCancelSource;
    MockTransport->RegisterMockHandler(
        5092,
        5093,
        [&MidSendCancelSource](const FNetPacketHeader&, TConstArrayView<uint8>) -> TOptional<TArray<uint8>> {
            MidSendCancelSource.Cancel();
            return NullOpt;
        }
    );
    ENetRequestResult MidSendCancelResult = ENetRequestResult::Success;
    int32 MidSendCallbackCount = 0;
    const TGameStatusResult<uint32> MidSendRes = NetService.SendRawRequest(
        5092,
        5093,
        {},
        0.2f,
        [&MidSendCancelResult, &MidSendCallbackCount](ENetRequestResult Result, const FNetPacketHeader&, TConstArrayView<uint8>) {
            MidSendCancelResult = Result;
            ++MidSendCallbackCount;
        },
        MidSendCancelSource.GetToken()
    );
    TestTrue(TEXT("Send 期间令牌被取消时 SendRawRequest 返回 Failure"), MidSendRes.IsFailure());
    TestEqual(TEXT("错误码为 RequestCancelled"), MidSendRes.GetError().ErrorCode, Game::NetErrorCodes::RequestCancelled);
    TestEqual(TEXT("同步取消精确触发 1 次 Cancelled 回调"), MidSendCallbackCount, 1);
    TestEqual(TEXT("回调状态为 Cancelled"), MidSendCancelResult, ENetRequestResult::Cancelled);
    NetService.Tick(0.5f);
    TestEqual(TEXT("已同步取消的请求不再残留触发 TimedOut 二次回调"), MidSendCallbackCount, 1);

    ENetRequestResult TimedOutRpcStatus = ENetRequestResult::Success;
    (void)NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001,
        5002,
        DropReq,
        0.5f,
        [&TimedOutRpcStatus](ENetRequestResult Result, const FGameNetTestPurchaseRsp*) {
            TimedOutRpcStatus = Result;
        }
    );
    NetService.Tick(0.6f);
    TestEqual(TEXT("无响应请求超期触发 TimedOut"), TimedOutRpcStatus, ENetRequestResult::TimedOut);

    MockTransport->SetEchoUnregisteredMessages(true);
    FGameNetOutboundMessage DecoupledOutbound(6100, 77, TArray<uint8>{0xAA, 0xBB, 0xCC});
    (void)MessageBus.BroadcastMessage(TAG_Game_Net_Outbound, DecoupledOutbound);
    NetService.Tick(0.05f);
    TestEqual(TEXT("回环消息协议 ID 为 6100"), BusInboundMessages.Last().MessageId, 6100u);
    MockTransport->SetEchoUnregisteredMessages(false);

    NetService.SetSerializer(MakeShared<FMemoryArchiveNetSerializer>());
    int32 BinaryPushHits = 0;
    const int64 StructHandlerId = NetService.RegisterStructHandler<FGameNetTestPurchaseReq>(
        6200,
        [&BinaryPushHits](const FNetPacketHeader&, const FGameNetTestPurchaseReq& PushedReq) {
            if (PushedReq.ShopItemId == 888) {
                ++BinaryPushHits;
            }
        }
    );
    MockTransport->SetEchoUnregisteredMessages(true);
    FGameNetTestPurchaseReq BinaryPushPayload;
    BinaryPushPayload.ShopItemId = 888;
    TestTrue(TEXT("热切换为 UE 二进制 Archive 序列化器后发送成功"), NetService.SendStruct(6200, BinaryPushPayload).IsSuccess());
    NetService.Tick(0.05f);
    TestEqual(TEXT("强类型常驻监听器成功反解二进制负载"), BinaryPushHits, 1);
    TestTrue(TEXT("成功注销强类型监听器"), NetService.UnregisterHandler(6200, StructHandlerId));
    MockTransport->SetEchoUnregisteredMessages(false);

    NetService.Tick(2.0f);
    NetService.Tick(0.05f);
    TestTrue(
        TEXT("心跳 Ping 自动发出并经 Pong 计算得到约 50ms RTT"),
        FMath::IsNearlyEqual(NetService.GetLastRttMilliseconds(), 50.0f, 1.0f)
    );
    TestTrue(
        TEXT("平滑平均 RTT 同步更新"),
        FMath::IsNearlyEqual(NetService.GetAverageRttMilliseconds(), 50.0f, 1.0f)
    );

    MockTransport->UnregisterMockHandler(NET_MSG_HEARTBEAT_PING);
    MockTransport->SetAcceptConnections(false);
    NetService.Tick(6.1f);
    TestEqual(TEXT("心跳静默超时主动断开后自动进入 Reconnecting 状态"), NetService.GetConnectionState(), ENetConnectionState::Reconnecting);
    TestEqual(TEXT("第 1 轮退避尝试计数为 1"), NetService.GetReconnectAttempt(), 1);

    NetService.Tick(1.1f);
    TestEqual(TEXT("第 1 次重连被拒后进入第 2 轮退避"), NetService.GetReconnectAttempt(), 2);

    NetService.Tick(2.1f);
    TestEqual(TEXT("重连次数耗尽后最终回落 Disconnected 状态"), NetService.GetConnectionState(), ENetConnectionState::Disconnected);
    TestEqual(TEXT("总线收到最终 Disconnected 广播"), BusStateChanges.Last().ConnectionState, ENetConnectionState::Disconnected);

    MockTransport->SetAcceptConnections(false);
    TestFalse(TEXT("底层传输拒连时 Connect 返回 false"), NetService.Connect(TEXT("mock://rejected_direct")));
    MockTransport->SetAcceptConnections(true);

    TestTrue(TEXT("耗尽后允许手动重新 Connect"), NetService.Connect(TEXT("mock://recovered")));

    FCancellationTokenSource WorkerReqCancelSource;
    ENetRequestResult WorkerCancelStatus = ENetRequestResult::Success;
    const TGameStatusResult<uint32> WorkerReqRes = NetService.SendRawRequest(
        5098u,
        5099u,
        {},
        5.0f,
        [&WorkerCancelStatus](ENetRequestResult Result, const FNetPacketHeader&, TConstArrayView<uint8>) {
            WorkerCancelStatus = Result;
        },
        WorkerReqCancelSource.GetToken()
    );
    TestTrue(TEXT("建立待工作线程取消请求成功"), WorkerReqRes.IsSuccess());
    Async(EAsyncExecution::ThreadPool, [&WorkerReqCancelSource]() {
        WorkerReqCancelSource.Cancel();
    }).Wait();
    FGameThreadTaskRunner::FlushInFlightTasks();
    TestEqual(TEXT("工作线程触发令牌取消后在 GameThread 安全取消挂起请求"), WorkerCancelStatus, ENetRequestResult::Cancelled);

    MockTransport->RegisterMockHandler(
        5094,
        5095,
        [&MockTransport](const FNetPacketHeader&, TConstArrayView<uint8>) -> TOptional<TArray<uint8>> {
            MockTransport->SimulateRemoteDisconnect(TEXT("DropDuringSend"));
            return NullOpt;
        }
    );
    ENetRequestResult MidSendDropResult = ENetRequestResult::Success;
    int32 MidSendDropHits = 0;
    const TGameStatusResult<uint32> MidSendDropRes = NetService.SendRawRequest(
        5094,
        5095,
        {},
        0.2f,
        [&MidSendDropResult, &MidSendDropHits](ENetRequestResult Result, const FNetPacketHeader&, TConstArrayView<uint8>) {
            MidSendDropResult = Result;
            ++MidSendDropHits;
        }
    );
    TestTrue(TEXT("发包期触发同步断线时 SendRawRequest 返回 Failure"), MidSendDropRes.IsFailure());
    TestEqual(TEXT("发包期断线错误码为 NotConnected"), MidSendDropRes.GetError().ErrorCode, Game::NetErrorCodes::NotConnected);
    TestEqual(TEXT("发包期断线回调立即收到 ConnectionClosed"), MidSendDropResult, ENetRequestResult::ConnectionClosed);
    TestEqual(TEXT("发包期断线回调仅触发 1 次"), MidSendDropHits, 1);
    NetService.Disconnect(1000, TEXT("CancelReconnectAfterDrop"));
    NetService.Tick(0.5f);
    TestEqual(TEXT("发包期断线未残留僵尸超时回调"), MidSendDropHits, 1);

    TestTrue(TEXT("重连以验证 Disconnect 回调内重入 Connect 安全"), NetService.Connect(TEXT("mock://before_reentrant_disc")));
    bool bReconnectedInsideDisconnect = false;
    (void)NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001,
        5002,
        DropReq,
        5.0f,
        [&NetService, &bReconnectedInsideDisconnect](ENetRequestResult Result, const FGameNetTestPurchaseRsp*) {
            if (Result == ENetRequestResult::ConnectionClosed && !bReconnectedInsideDisconnect) {
                bReconnectedInsideDisconnect = NetService.Connect(TEXT("mock://fallback"));
            }
        }
    );
    NetService.Disconnect(1000, TEXT("TriggerReentrantFallback"));
    TestTrue(TEXT("Disconnect 触发的挂起回调内重入 Connect 成功"), bReconnectedInsideDisconnect);
    TestTrue(TEXT("重入建立的备用连接未被外层 Disconnect 误杀"), NetService.IsConnected());
    TestEqual(
        TEXT("备用连接端点完整保留为 mock://fallback"),
        MockTransport->GetConnectedEndpoint(),
        FString(TEXT("mock://fallback"))
    );

    NetService.Disconnect(1000, TEXT("CleanExit"));
    TestEqual(TEXT("主动 Disconnect 后保持 Disconnected 不触发重连"), NetService.GetConnectionState(), ENetConnectionState::Disconnected);

    StateBusHandle.Unregister();
    InboundBusHandle.Unregister();
    GameInstance->Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetServiceSubsystemCoroTest,
    "Game.Net.Service.SubsystemCoro",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 RequestStructAsync C++20 协程门面成功、取消、超时与宿主销毁自毁熔断全路径
 * @param Parameters 自动化测试参数
 * @return 测试是否全部通过
 */
bool FGameNetServiceSubsystemCoroTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
    GameInstance->InitializeStandalone(FName(TEXT("GameNetServiceCoroTestWorld")));

    UGameNetServiceSubsystem& NetService = UGameNetServiceSubsystem::Get(GameInstance);
    const TSharedRef<FMockNetTransport> MockTransport = MakeShared<FMockNetTransport>();
    NetService.SetTransport(MockTransport);

    bool bDropReplies = false;
    MockTransport->RegisterMockHandler(
        5001,
        5002,
        [&NetService, &bDropReplies](const FNetPacketHeader&, TConstArrayView<uint8> ReqBytes) -> TOptional<TArray<uint8>> {
            if (bDropReplies) {
                return NullOpt;
            }
            const TGameStatusResult<FGameNetTestPurchaseReq> Req =
                NetService.GetSerializer()->DeserializeStruct<FGameNetTestPurchaseReq>(ReqBytes);
            if (Req.IsFailure()) {
                return NullOpt;
            }
            FGameNetTestPurchaseRsp Rsp;
            Rsp.bSuccess = true;
            Rsp.RemainingGold = 10000 - Req.GetValue().BuyCount * 250;
            Rsp.DiscountRate = 0.9f;
            Rsp.ReceiptMessage = FString::Printf(TEXT("Item_%d_OK"), Req.GetValue().ShopItemId);
            const TGameStatusResult<TArray<uint8>> EncodedRsp = NetService.GetSerializer()->SerializeStruct(Rsp);
            return EncodedRsp.IsSuccess() ? EncodedRsp.GetValue() : TOptional<TArray<uint8>>{};
        }
    );

    ENetRequestResult DisconnectedCoroStatus = ENetRequestResult::Success;
    int32 DisconnectedCoroGold = 0;
    const TGameCoroTask<int32> DisconnectedCoroTask = RunCoroPurchaseRpc(
        NetService,
        100,
        1,
        5.0f,
        FCancellationToken::None(),
        DisconnectedCoroStatus,
        DisconnectedCoroGold
    );
    TestTrue(TEXT("断线态发起协程 RPC 同步恢复完成"), DisconnectedCoroTask.IsDone());
    TestEqual(TEXT("断线态协程 RPC 精确返回 SendFailed"), DisconnectedCoroStatus, ENetRequestResult::SendFailed);

    TestTrue(TEXT("连接 Mock 端点"), NetService.Connect(TEXT("mock://coro_test")));

    FCancellationTokenSource PreCancelledSource;
    PreCancelledSource.Cancel();
    ENetRequestResult PreCancelledCoroStatus = ENetRequestResult::Success;
    int32 PreCancelledCoroGold = 0;
    const TGameCoroTask<int32> PreCancelledCoroTask = RunCoroPurchaseRpc(
        NetService,
        100,
        1,
        5.0f,
        PreCancelledSource.GetToken(),
        PreCancelledCoroStatus,
        PreCancelledCoroGold
    );
    TestTrue(TEXT("预取消令牌发起协程 RPC 同步恢复完成"), PreCancelledCoroTask.IsDone());
    TestEqual(TEXT("预取消令牌协程 RPC 精确返回 Cancelled"), PreCancelledCoroStatus, ENetRequestResult::Cancelled);

    ENetRequestResult CoroRpcStatus = ENetRequestResult::SendFailed;
    int32 CoroRemainingGold = 0;
    TGameCoroTask<int32> CoroTask = RunCoroPurchaseRpc(
        NetService,
        101,
        3,
        5.0f,
        FCancellationToken::None(),
        CoroRpcStatus,
        CoroRemainingGold
    );
    TestFalse(TEXT("协程挂起等待网络回包未就绪"), CoroTask.IsDone());
    NetService.Tick(0.05f);
    TestTrue(TEXT("网络回包后协程正常恢复并完成"), CoroTask.IsDone());
    TestTrue(TEXT("协程执行状态为成功"), CoroTask.GetResult().IsSuccess());
    TestEqual(TEXT("协程返回值正确"), CoroTask.GetResult().GetValue(), 9250);
    TestEqual(TEXT("协程提取回包状态成功"), CoroRpcStatus, ENetRequestResult::Success);

    bDropReplies = true;
    FCancellationTokenSource CoroCancelSource;
    ENetRequestResult CancelledStatus = ENetRequestResult::Success;
    int32 CancelledGold = 0;
    TGameCoroTask<int32> CancelTask = RunCoroPurchaseRpc(
        NetService,
        102,
        1,
        5.0f,
        CoroCancelSource.GetToken(),
        CancelledStatus,
        CancelledGold
    );
    TestFalse(TEXT("待取消协程处于挂起态"), CancelTask.IsDone());
    CoroCancelSource.Cancel();
    TestTrue(TEXT("取消令牌触发后协程立即恢复结束"), CancelTask.IsDone());
    TestEqual(TEXT("协程收到精确的 Cancelled 错误枚举"), CancelledStatus, ENetRequestResult::Cancelled);

    ENetRequestResult TimeoutStatus = ENetRequestResult::Success;
    int32 TimeoutGold = 0;
    TGameCoroTask<int32> TimeoutTask = RunCoroPurchaseRpc(
        NetService,
        103,
        1,
        0.5f,
        FCancellationToken::None(),
        TimeoutStatus,
        TimeoutGold
    );
    NetService.Tick(0.6f);
    TestTrue(TEXT("超时后协程恢复完成"), TimeoutTask.IsDone());
    TestEqual(TEXT("协程收到精确的 TimedOut 错误枚举"), TimeoutStatus, ENetRequestResult::TimedOut);
    bDropReplies = false;

    bool bCoroPostAwaitRan = false;
    UGameInstance* TempCoroOwner = NewObject<UGameInstance>();
    TGameCoroTask<void> GuardedTask = RunCoroGuardedPurchaseRpc(
        NetService,
        TempCoroOwner,
        bCoroPostAwaitRan
    );
    TestFalse(TEXT("守卫协程处于挂起状态"), GuardedTask.IsDone());
    TempCoroOwner->MarkAsGarbage();
    NetService.Tick(0.05f);
    TestFalse(TEXT("宿主销毁后挂起点后的代码绝不执行"), bCoroPostAwaitRan);
    TestTrue(TEXT("宿主销毁后协程处于已取消终态"), GuardedTask.IsCancelled());

    GameInstance->Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetServiceHotSwapInCallbackTest,
    "Game.Net.Service.HotSwapInCallback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证收包回调内热切换传输时旧驱动在 Tick 调用栈内保持存活，不发生 UAF
 * @param Parameters 自动化测试参数
 * @return 热切换完成且当前驱动为新实例返回 true
 */
bool FGameNetServiceHotSwapInCallbackTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
    GameInstance->InitializeStandalone(FName(TEXT("GameNetServiceHotSwapTestWorld")));

    UGameNetServiceSubsystem& NetService = UGameNetServiceSubsystem::Get(GameInstance);
    const TSharedRef<FMockNetTransport> TransportB = MakeShared<FMockNetTransport>();
    TWeakPtr<FMockNetTransport> WeakTransportA;

    {
        const TSharedRef<FMockNetTransport> TransportA = MakeShared<FMockNetTransport>();
        WeakTransportA = TransportA;
        NetService.SetTransport(TransportA);
        TestTrue(TEXT("应成功连接传输 A"), NetService.Connect(TEXT("mock://hot-swap-a")));
        TestTrue(TEXT("应成功注入服务端推送"), TransportA->SimulateServerPush(6001, {}, 0));
    }

    TestTrue(TEXT("Tick 前仅子系统持有旧传输 A"), WeakTransportA.IsValid());

    bool bSwappedInCallback = false;
    bool bOldTransportAliveDuringSwap = false;
    NetService.RegisterRawHandler(
        6001,
        [&NetService, TransportB, WeakTransportA, &bSwappedInCallback, &bOldTransportAliveDuringSwap](
            [[maybe_unused]] const FNetPacketHeader& Header,
            [[maybe_unused]] TConstArrayView<uint8> Payload
        ) {
            NetService.SetTransport(TransportB);
            bSwappedInCallback = true;
            bOldTransportAliveDuringSwap = WeakTransportA.IsValid();
        }
    );

    NetService.Tick(0.05f);

    TestTrue(TEXT("收包回调内应完成热切换"), bSwappedInCallback);
    TestTrue(TEXT("热切换回调执行期间 Tick 局部强引用应保活旧传输 A"), bOldTransportAliveDuringSwap);
    TestFalse(TEXT("Tick 返回后旧传输 A 应已彻底析构释放"), WeakTransportA.IsValid());
    TestEqual(
        TEXT("热切换后当前传输应为 B"),
        NetService.GetTransport().Get(),
        static_cast<INetTransport*>(&TransportB.Get())
    );

    GameInstance->Shutdown();
    return true;
}

namespace {

/**
 * @brief 模拟握手永不响应的传输驱动桩，用于验证应用层 Connecting 超时与重连联动
 */
class FStallingConnectTransport final : public INetTransport {
public:
    TGameStatusResult<void> Connect(const FString& Endpoint) override {
        if (Endpoint.IsEmpty()) {
            return TGameStatusResult<void>::Failure(
                Game::ModuleId::Net,
                Game::NetErrorCodes::InvalidEndpoint,
                TEXT("Empty endpoint")
            );
        }
        ++ConnectCount;
        CurrentState = ENetConnectionState::Connecting;
        StateChangedEvent.Broadcast(CurrentState);
        return TGameStatusResult<void>::Success();
    }

    void Disconnect(int32 ReasonCode, const FString& ReasonDetail) override {
        if (CurrentState == ENetConnectionState::Disconnected) {
            return;
        }
        LastDisconnectCode = ReasonCode;
        LastDisconnectReason = ReasonDetail;
        CurrentState = ENetConnectionState::Disconnected;
        StateChangedEvent.Broadcast(CurrentState);
    }

    TGameStatusResult<void> Send(const FNetPacketHeader&, TConstArrayView<uint8>) override {
        return TGameStatusResult<void>::Failure(
            Game::ModuleId::Net,
            Game::NetErrorCodes::NotConnected,
            TEXT("Not connected")
        );
    }

    [[nodiscard]] ENetConnectionState GetState() const noexcept override {
        return CurrentState;
    }

    void Tick([[maybe_unused]] float DeltaTimeSeconds) override {
    }

    FOnNetConnectionStateChanged& OnStateChanged() override {
        return StateChangedEvent;
    }

    FOnNetPacketReceived& OnPacketReceived() override {
        return PacketReceivedEvent;
    }

    FOnNetTransportError& OnTransportError() override {
        return TransportErrorEvent;
    }

public:
    int32 ConnectCount{0};
    int32 LastDisconnectCode{0};
    FString LastDisconnectReason;

private:
    ENetConnectionState CurrentState{ENetConnectionState::Disconnected};
    FOnNetConnectionStateChanged StateChangedEvent;
    FOnNetPacketReceived PacketReceivedEvent;
    FOnNetTransportError TransportErrorEvent;
};

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetServiceConnectTimeoutTest,
    "Game.Net.Service.ConnectTimeout",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证底层传输停留在 Connecting 无响应时，子系统应用层握手超时能断开并衔接重连策略
 * @param Parameters 自动化测试参数
 * @return 测试是否全部通过
 */
bool FGameNetServiceConnectTimeoutTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
    GameInstance->InitializeStandalone(FName(TEXT("GameNetServiceConnectTimeoutTestWorld")));

    UGameNetServiceSubsystem& NetService = UGameNetServiceSubsystem::Get(GameInstance);
    const TSharedRef<FStallingConnectTransport> StallingTransport = MakeShared<FStallingConnectTransport>();
    NetService.SetTransport(StallingTransport);
    NetService.SetConnectTimeoutSeconds(1.5f);

    FNetReconnectConfig ReconnectCfg;
    ReconnectCfg.bEnableAutoReconnect = true;
    ReconnectCfg.BaseDelaySeconds = 1.0f;
    ReconnectCfg.MaxDelaySeconds = 2.0f;
    ReconnectCfg.MaxRetryAttempts = 1;
    ReconnectCfg.JitterRatio = 0.0f;
    NetService.SetReconnectConfig(ReconnectCfg, 42);

    TestTrue(TEXT("发起阻塞握手连接成功"), NetService.Connect(TEXT("wss://blackhole.example.com/ws")));
    TestEqual(TEXT("进入 Connecting 状态"), NetService.GetConnectionState(), ENetConnectionState::Connecting);
    TestEqual(TEXT("初始连接次数为 1"), StallingTransport->ConnectCount, 1);

    NetService.Tick(1.0f);
    TestEqual(TEXT("未达超时阈值前维持 Connecting"), NetService.GetConnectionState(), ENetConnectionState::Connecting);

    NetService.Tick(0.6f);
    TestEqual(TEXT("超出握手超时后底层以 1006 断开"), StallingTransport->LastDisconnectCode, 1006);
    TestEqual(TEXT("超时断开后自动转入 Reconnecting 状态"), NetService.GetConnectionState(), ENetConnectionState::Reconnecting);
    TestEqual(TEXT("已调度第 1 次自动重连"), NetService.GetReconnectAttempt(), 1);

    NetService.Tick(1.1f);
    TestEqual(TEXT("退避到期后重新发起第 2 次连接尝试"), StallingTransport->ConnectCount, 2);
    TestEqual(TEXT("重连阶段继续按 Connecting 追踪超时"), StallingTransport->GetState(), ENetConnectionState::Connecting);

    NetService.Tick(1.6f);
    TestEqual(TEXT("重连握手再次超时且配额耗尽后落回 Disconnected"), NetService.GetConnectionState(), ENetConnectionState::Disconnected);

    GameInstance->Shutdown();
    return true;
}

namespace {

/**
 * @brief 可配置失败注入的网络序列化器桩（覆盖序列化失败与反序列化失败路径）
 */
class FFaultyNetSerializer final : public INetSerializer {
public:
    bool bFailSerialize = false;
    bool bFailDeserialize = false;
    FMemoryArchiveNetSerializer Delegate;

    /**
     * @brief 序列化结构体或注入失败
     * @param StructData 结构体内存首地址
     * @param StructType 反射元数据
     * @param OutBytes 输出字节缓冲
     * @return 成功或注入失败态
     */
    [[nodiscard]] TGameStatusResult<void> SerializeToBuffer(
        const void* StructData,
        const UStruct* StructType,
        TArray<uint8>& OutBytes
    ) const override {
        if (bFailSerialize) {
            OutBytes.Reset();
            return TGameStatusResult<void>::Failure(
                Game::ModuleId::Net,
                Game::NetErrorCodes::SerializationFailed,
                TEXT("InjectedSerializeFailure")
            );
        }
        return Delegate.SerializeToBuffer(StructData, StructType, OutBytes);
    }

    /**
     * @brief 反序列化结构体或注入失败
     * @param InBytes 输入字节切片
     * @param StructType 反射元数据
     * @param OutStructData 目标结构体内存首地址
     * @return 成功或注入失败态
     */
    [[nodiscard]] TGameStatusResult<void> Deserialize(
        TConstArrayView<uint8> InBytes,
        const UStruct* StructType,
        void* OutStructData
    ) const override {
        if (bFailDeserialize) {
            return TGameStatusResult<void>::Failure(
                Game::ModuleId::Net,
                Game::NetErrorCodes::SerializationFailed,
                TEXT("InjectedDeserializeFailure")
            );
        }
        return Delegate.Deserialize(InBytes, StructType, OutStructData);
    }
};

/**
 * @brief 验证空派发闭包的 TNetRequestStructAwaiter 触发协程熔断的测试协程
 * @param OutPostAwaitReached 输出挂起点后是否执行
 * @return 异步协程任务句柄
 */
TGameCoroTask<void> RunNullDispatchAwaiterCoro(bool& OutPostAwaitReached) {
    TNetRequestStructAwaiter<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp> EmptyAwaiter(nullptr);
    (void)co_await MoveTemp(EmptyAwaiter);
    OutPostAwaitReached = true;
    co_return;
}

/**
 * @brief 模拟“处于 Connected 状态但 Send 失败”的传输桩件，验证 SendRawRequest 下行失败路径
 */
class FFaultySendConnectedTransport final : public INetTransport {
public:
    ENetConnectionState State{ENetConnectionState::Connected};
    FOnNetConnectionStateChanged StateChangedEvent;
    FOnNetPacketReceived PacketReceivedEvent;
    FOnNetTransportError TransportErrorEvent;

    TGameStatusResult<void> Connect(const FString&) override {
        State = ENetConnectionState::Connected;
        return TGameStatusResult<void>::Success();
    }

    void Disconnect(int32, const FString&) override {
        State = ENetConnectionState::Disconnected;
    }

    TGameStatusResult<void> Send(const FNetPacketHeader&, TConstArrayView<uint8>) override {
        return TGameStatusResult<void>::Failure(
            Game::ModuleId::Net,
            Game::NetErrorCodes::InvalidPacketHeader,
            TEXT("InjectedConnectedSendFailure")
        );
    }

    [[nodiscard]] ENetConnectionState GetState() const noexcept override {
        return State;
    }

    void Tick(float) override {
    }

    FOnNetConnectionStateChanged& OnStateChanged() override {
        return StateChangedEvent;
    }

    FOnNetPacketReceived& OnPacketReceived() override {
        return PacketReceivedEvent;
    }

    FOnNetTransportError& OnTransportError() override {
        return TransportErrorEvent;
    }
};

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetServiceBoundaryAndSerializerFaultTest,
    "Game.Net.Service.BoundaryAndSerializerFaults",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 GetPtr 多上下文分支、空传输/空序列化器、序列化故障注入、取消令牌及空派发协程等待器边界
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameNetServiceBoundaryAndSerializerFaultTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TestNull(TEXT("GetPtr(nullptr) 返回 nullptr"), UGameNetServiceSubsystem::GetPtr(nullptr));

    USceneComponent* OrphanComp = NewObject<USceneComponent>(GetTransientPackage());
    TestNull(TEXT("无 World 的孤立对象 GetPtr 返回 nullptr"), UGameNetServiceSubsystem::GetPtr(OrphanComp));

    UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
    GameInstance->InitializeStandalone(FName(TEXT("GameNetServiceBoundaryTestWorld")));
    UGameNetServiceSubsystem& NetService = UGameNetServiceSubsystem::Get(GameInstance);

    UGameplayMessageSubsystem* SiblingMsgSub = GameInstance->GetSubsystem<UGameplayMessageSubsystem>();
    TestEqual(TEXT("经同级 GameInstanceSubsystem 获取 NetService 精确匹配"), UGameNetServiceSubsystem::GetPtr(SiblingMsgSub), &NetService);
    TestEqual(TEXT("经 UWorld 上下文获取 NetService 精确匹配"), UGameNetServiceSubsystem::GetPtr(GameInstance->GetWorld()), &NetService);

    NetService.SetConnectTimeoutSeconds(-5.0f);
    TestEqual(TEXT("负数握手超时阈值被钳制为 0"), NetService.GetConnectTimeoutSeconds(), 0.0f);
    NetService.SetConnectTimeoutSeconds(3.5f);
    TestTrue(TEXT("正数握手超时阈值查询一致"), FMath::IsNearlyEqual(NetService.GetConnectTimeoutSeconds(), 3.5f));

    FNetReconnectConfig EntropyCfg;
    EntropyCfg.bEnableAutoReconnect = false;
    NetService.SetReconnectConfig(EntropyCfg);

    NetService.SetTransport(nullptr);
    TestFalse(TEXT("空传输驱动时 Connect 返回 false"), NetService.Connect(TEXT("mock://loopback")));
    TestTrue(TEXT("空传输驱动时 SendRaw 返回失败"), NetService.SendRaw(100u, TConstArrayView<uint8>{}).IsFailure());
    TestTrue(
        TEXT("空传输驱动时 SendRawRequest 返回失败"),
        NetService.SendRawRequest(100u, 101u, TConstArrayView<uint8>{}, 1.0f, nullptr).IsFailure()
    );

    const TSharedRef<FMockNetTransport> MockTransport = MakeShared<FMockNetTransport>();
    NetService.SetTransport(MockTransport);
    TestFalse(TEXT("空 Endpoint Connect 返回 false"), NetService.Connect(TEXT("")));
    TestTrue(TEXT("未连接时 SendRaw 返回失败"), NetService.SendRaw(100u, TConstArrayView<uint8>{}).IsFailure());
    TestTrue(TEXT("连接至 Mock 传输层成功"), NetService.Connect(TEXT("mock://boundary")));
    TestFalse(TEXT("已连接态重复 Connect 被拒绝"), NetService.Connect(TEXT("mock://boundary")));

    FGameNetTestPurchaseReq Req;
    Req.ShopItemId = 42;
    Req.BuyCount = 2;
    Req.CouponToken = TEXT("FAULT");

    NetService.SetSerializer(nullptr);
    TestNotNull(TEXT("传入 nullptr 时 SetSerializer 拒绝置空并保留原序列化器"), NetService.GetSerializer().Get());
    TestEqual(
        TEXT("空回调 RegisterStructHandler 返回 0"),
        NetService.RegisterStructHandler<FGameNetTestPurchaseRsp>(5002u, nullptr),
        0LL
    );

    ENetRequestResult CoroResult = ENetRequestResult::Success;
    int32 CoroGold = 0;

    const TSharedRef<FFaultyNetSerializer> FaultySerializer = MakeShared<FFaultyNetSerializer>();
    NetService.SetSerializer(FaultySerializer);

    FaultySerializer->bFailSerialize = true;
    TestTrue(TEXT("序列化失败时 SendStruct 返回失败"), NetService.SendStruct(5001u, Req).IsFailure());
    TestTrue(
        TEXT("序列化失败时 SendStructRequest 返回失败"),
        NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
            5001u,
            5002u,
            Req,
            1.0f,
            [](ENetRequestResult, const FGameNetTestPurchaseRsp*) {}
        ).IsFailure()
    );
    CoroResult = ENetRequestResult::Success;
    (void)RunCoroPurchaseRpc(NetService, 42, 1, 1.0f, FCancellationToken{}, CoroResult, CoroGold);
    TestEqual(TEXT("序列化失败时 RequestStructAsync 返回 SendFailed"), CoroResult, ENetRequestResult::SendFailed);

    FaultySerializer->bFailSerialize = false;
    FCancellationTokenSource PreCancelSrc;
    PreCancelSrc.Cancel();
    ENetRequestResult SyncReqResult = ENetRequestResult::Success;
    const TGameStatusResult<uint32> CancelledSyncReq = NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001u,
        5002u,
        Req,
        1.0f,
        [&SyncReqResult](ENetRequestResult Res, const FGameNetTestPurchaseRsp*) {
            SyncReqResult = Res;
        },
        PreCancelSrc.GetToken()
    );
    TestTrue(TEXT("预取消令牌 SendStructRequest 返回失败"), CancelledSyncReq.IsFailure());
    CoroResult = ENetRequestResult::Success;
    (void)RunCoroPurchaseRpc(NetService, 42, 1, 1.0f, PreCancelSrc.GetToken(), CoroResult, CoroGold);
    TestEqual(TEXT("预取消令牌 RequestStructAsync 返回 Cancelled"), CoroResult, ENetRequestResult::Cancelled);

    FaultySerializer->bFailDeserialize = true;
    int32 BadStructPushCount = 0;
    const int64 StructHandlerId = NetService.RegisterStructHandler<FGameNetTestPurchaseRsp>(
        5099u,
        [&BadStructPushCount](const FNetPacketHeader&, const FGameNetTestPurchaseRsp&) {
            ++BadStructPushCount;
        }
    );
    TestTrue(TEXT("注册结构体推送处理器成功"), StructHandlerId > 0LL);

    FNetPacketHeader PushHeader;
    PushHeader.MessageId = 5099u;
    PushHeader.SequenceId = 0u;
    TArray<uint8> DummyBytes{ 1, 2, 3, 4 };
    MockTransport->SimulateServerPush(5099u, DummyBytes, 0u);
    NetService.Tick(0.016f);
    TestEqual(TEXT("推送反序列化失败时结构体回调不触发"), BadStructPushCount, 0);
    TestTrue(TEXT("注销结构体推送处理器成功"), NetService.UnregisterHandler(5099u, StructHandlerId));

    ENetRequestResult SyncDeserResult = ENetRequestResult::Success;
    const TGameStatusResult<uint32> DeserReqId = NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001u,
        5002u,
        Req,
        5.0f,
        [&SyncDeserResult](ENetRequestResult Res, const FGameNetTestPurchaseRsp*) {
            SyncDeserResult = Res;
        }
    );
    if (TestTrue(TEXT("发起 SendStructRequest 成功以验证反序列化失败回包"), DeserReqId.IsSuccess())) {
        MockTransport->SimulateServerPush(5002u, DummyBytes, DeserReqId.GetValue());
        NetService.Tick(0.016f);
        TestEqual(TEXT("SendStructRequest 收到坏载荷返回 DeserializeFailed"), SyncDeserResult, ENetRequestResult::DeserializeFailed);
    }

    uint32 CapturedCoroReqSeq = 0u;
    MockTransport->RegisterMockHandler(
        5001u,
        5002u,
        [&CapturedCoroReqSeq](const FNetPacketHeader& Hdr, TConstArrayView<uint8>) -> TOptional<TArray<uint8>> {
            CapturedCoroReqSeq = Hdr.SequenceId;
            return NullOpt;
        }
    );
    CoroResult = ENetRequestResult::Success;
    (void)RunCoroPurchaseRpc(NetService, 42, 1, 5.0f, FCancellationToken{}, CoroResult, CoroGold);
    if (TestTrue(TEXT("协程请求已捕获底层请求序列号"), CapturedCoroReqSeq > 0u)) {
        MockTransport->SimulateServerPush(5002u, DummyBytes, CapturedCoroReqSeq);
        NetService.Tick(0.016f);
        TestEqual(TEXT("RequestStructAsync 收到坏载荷返回 DeserializeFailed"), CoroResult, ENetRequestResult::DeserializeFailed);
    }
    MockTransport->UnregisterMockHandler(5001u);

    bool bPostAwaitReached = false;
    (void)RunNullDispatchAwaiterCoro(bPostAwaitReached);
    TestFalse(TEXT("空 DispatchFn 的 TNetRequestStructAwaiter 立即熔断销毁协程帧"), bPostAwaitReached);

    const TGameStatusResult<uint32> NullCbRes = NetService.SendStructRequest<FGameNetTestPurchaseReq, FGameNetTestPurchaseRsp>(
        5001u,
        5002u,
        Req,
        1.0f,
        nullptr
    );
    TestTrue(TEXT("空回调 SendStructRequest 返回失败"), NullCbRes.IsFailure());

    const TSharedRef<FWebSocketNetTransport> HandshakeTimeoutWs = MakeShared<FWebSocketNetTransport>(
        1024u,
        [](const FString&, const FString&, const TMap<FString, FString>&) -> TSharedPtr<IWebSocket> {
            return nullptr;
        }
    );
    NetService.Disconnect(1000, TEXT("SwitchToWs"));
    NetService.SetTransport(HandshakeTimeoutWs);
    NetService.SetConnectTimeoutSeconds(0.05f);
    TestFalse(TEXT("空 Socket 工厂在 WebSocket 下拒绝连接"), NetService.Connect(TEXT("wss://timeout.example.com/ws")));
    NetService.SetTransport(nullptr);
    TestTrue(
        TEXT("无传输驱动时 SendRaw 返回 NotConnected"),
        NetService.SendRaw(5001u, TConstArrayView<uint8>{}).IsFailure()
    );

    ENetRequestResult RawPreCancelResult = ENetRequestResult::Success;
    const TGameStatusResult<uint32> RawPreCancelRes = NetService.SendRawRequest(
        5001u,
        5002u,
        TConstArrayView<uint8>{},
        1.0f,
        [&RawPreCancelResult](ENetRequestResult Result, const FNetPacketHeader&, TConstArrayView<uint8>) {
            RawPreCancelResult = Result;
        },
        PreCancelSrc.GetToken()
    );
    TestTrue(TEXT("预取消令牌直调 SendRawRequest 返回 RequestCancelled"), RawPreCancelRes.IsFailure());
    TestEqual(TEXT("预取消直调 SendRawRequest 触发 Cancelled 回调"), RawPreCancelResult, ENetRequestResult::Cancelled);

    const TSharedRef<FFaultySendConnectedTransport> FaultSendTransport = MakeShared<FFaultySendConnectedTransport>();
    NetService.SetTransport(FaultSendTransport);
    ENetRequestResult RawSendFailResult = ENetRequestResult::Success;
    const TGameStatusResult<uint32> RawSendFailRes = NetService.SendRawRequest(
        5001u,
        5002u,
        TConstArrayView<uint8>{},
        1.0f,
        [&RawSendFailResult](ENetRequestResult Result, const FNetPacketHeader&, TConstArrayView<uint8>) {
            RawSendFailResult = Result;
        }
    );
    TestTrue(TEXT("已连接但底层 Send 失败时 SendRawRequest 返回 Failure"), RawSendFailRes.IsFailure());
    TestEqual(TEXT("已连接发送失败精确回调 SendFailed"), RawSendFailResult, ENetRequestResult::SendFailed);
    NetService.SetTransport(nullptr);

    GameInstance->Shutdown();
    return true;
}

#endif
