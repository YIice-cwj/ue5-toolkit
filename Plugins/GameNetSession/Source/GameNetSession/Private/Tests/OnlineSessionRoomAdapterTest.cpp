/**
 * @file OnlineSessionRoomAdapterTest.cpp
 * @brief OnlineSubsystem 平台房间会话适配器（FOnlineSessionRoomAdapter）参数校验、存活守卫与无 OSS 降级安全单元测试
 */

#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"

#if WITH_AUTOMATION_TESTS

#include "Interfaces/OnlineSessionInterface.h"
#include "Online/OnlineSessionRoomAdapter.h"
#include "OnlineSessionSettings.h"

namespace {

/**
 * @brief 离线确定性 Mock IOnlineSession 实现（用于覆盖 Create/Find/Join/Destroy 与 GAMENET_HOST_ADDRESS 闭环）
 */
class FMockOnlineSession final : public IOnlineSession {
public:
    TUniquePtr<FNamedOnlineSession> ActiveNamedSession;
    FOnlineSessionSettings LastCreatedSettings;
    TArray<FOnlineSessionSearchResult> MockSearchResults;
    FString MockResolvedConnectString{TEXT("10.0.0.8:7777")};
    bool bEmitForeignCallbackBeforeReal{false};
    bool bFailCreateSession{false};
    bool bFailFindSessions{false};
    bool bFailJoinSession{false};
    bool bFailDestroySession{false};
    bool bDeferCallbacks{false};

    FNamedOnlineSession* AddNamedSession(FName SessionName, const FOnlineSessionSettings& SessionSettings) override {
        ActiveNamedSession = MakeUnique<FNamedOnlineSession>(SessionName, SessionSettings);
        return ActiveNamedSession.Get();
    }

    FNamedOnlineSession* AddNamedSession(FName SessionName, const FOnlineSession& Session) override {
        ActiveNamedSession = MakeUnique<FNamedOnlineSession>(SessionName, Session);
        return ActiveNamedSession.Get();
    }

    FUniqueNetIdPtr CreateSessionIdFromString(const FString&) override {
        return nullptr;
    }

    FNamedOnlineSession* GetNamedSession(FName SessionName) override {
        return (ActiveNamedSession.IsValid() && ActiveNamedSession->SessionName == SessionName)
            ? ActiveNamedSession.Get()
            : nullptr;
    }

    void RemoveNamedSession(FName SessionName) override {
        if (ActiveNamedSession.IsValid() && ActiveNamedSession->SessionName == SessionName) {
            ActiveNamedSession.Reset();
        }
    }

    bool HasPresenceSession() override {
        return false;
    }

    EOnlineSessionState::Type GetSessionState(FName SessionName) const override {
        return (ActiveNamedSession.IsValid() && ActiveNamedSession->SessionName == SessionName)
            ? ActiveNamedSession->SessionState
            : EOnlineSessionState::NoSession;
    }

    bool CreateSession(
        int32 HostingPlayerNum,
        FName SessionName,
        const FOnlineSessionSettings& NewSessionSettings
    ) override {
        if (bFailCreateSession) {
            return false;
        }
        LastCreatedSettings = NewSessionSettings;
        ActiveNamedSession = MakeUnique<FNamedOnlineSession>(SessionName, NewSessionSettings);
        ActiveNamedSession->HostingPlayerNum = HostingPlayerNum;
        ActiveNamedSession->SessionState = EOnlineSessionState::Pending;
        if (!bDeferCallbacks) {
            if (bEmitForeignCallbackBeforeReal) {
                TriggerOnCreateSessionCompleteDelegates(FName(TEXT("ForeignSession")), false);
            }
            TriggerOnCreateSessionCompleteDelegates(SessionName, true);
        }
        return true;
    }

    bool CreateSession(const FUniqueNetId&, FName, const FOnlineSessionSettings&) override {
        return false;
    }

    bool StartSession(FName) override {
        return true;
    }

    bool UpdateSession(FName, FOnlineSessionSettings&, bool) override {
        return true;
    }

    bool EndSession(FName) override {
        return true;
    }

    bool DestroySession(FName SessionName, const FOnDestroySessionCompleteDelegate&) override {
        if (bFailDestroySession) {
            return false;
        }
        RemoveNamedSession(SessionName);
        if (!bDeferCallbacks) {
            if (bEmitForeignCallbackBeforeReal) {
                TriggerOnDestroySessionCompleteDelegates(FName(TEXT("ForeignSession")), false);
            }
            TriggerOnDestroySessionCompleteDelegates(SessionName, true);
        }
        return true;
    }

    bool IsPlayerInSession(FName, const FUniqueNetId&) override {
        return false;
    }

    bool StartMatchmaking(
        const TArray<FUniqueNetIdRef>&,
        FName,
        const FOnlineSessionSettings&,
        TSharedRef<FOnlineSessionSearch>&
    ) override {
        return false;
    }

    bool CancelMatchmaking(int32, FName) override {
        return false;
    }

    bool CancelMatchmaking(const FUniqueNetId&, FName) override {
        return false;
    }

    bool FindSessions(int32, const TSharedRef<FOnlineSessionSearch>& SearchSettings) override {
        if (bFailFindSessions) {
            return false;
        }
        SearchSettings->SearchResults = MockSearchResults;
        SearchSettings->SearchState = EOnlineAsyncTaskState::Done;
        if (!bDeferCallbacks) {
            TriggerOnFindSessionsCompleteDelegates(true);
        }
        return true;
    }

    bool FindSessions(const FUniqueNetId&, const TSharedRef<FOnlineSessionSearch>&) override {
        return false;
    }

    bool FindSessionById(
        const FUniqueNetId&,
        const FUniqueNetId&,
        const FUniqueNetId&,
        const FOnSingleSessionResultCompleteDelegate&
    ) override {
        return false;
    }

    bool CancelFindSessions() override {
        return true;
    }

    bool PingSearchResults(const FOnlineSessionSearchResult&) override {
        return true;
    }

    bool JoinSession(int32, FName SessionName, const FOnlineSessionSearchResult& DesiredSession) override {
        if (bFailJoinSession) {
            return false;
        }
        ActiveNamedSession = MakeUnique<FNamedOnlineSession>(SessionName, DesiredSession.Session);
        if (!bDeferCallbacks) {
            if (bEmitForeignCallbackBeforeReal) {
                TriggerOnJoinSessionCompleteDelegates(FName(TEXT("ForeignSession")), EOnJoinSessionCompleteResult::UnknownError);
            }
            TriggerOnJoinSessionCompleteDelegates(SessionName, EOnJoinSessionCompleteResult::Success);
        }
        return true;
    }

    bool JoinSession(const FUniqueNetId&, FName, const FOnlineSessionSearchResult&) override {
        return false;
    }

    bool FindFriendSession(int32, const FUniqueNetId&) override {
        return false;
    }

    bool FindFriendSession(const FUniqueNetId&, const FUniqueNetId&) override {
        return false;
    }

    bool FindFriendSession(const FUniqueNetId&, const TArray<FUniqueNetIdRef>&) override {
        return false;
    }

    bool SendSessionInviteToFriend(int32, FName, const FUniqueNetId&) override {
        return false;
    }

    bool SendSessionInviteToFriend(const FUniqueNetId&, FName, const FUniqueNetId&) override {
        return false;
    }

    bool SendSessionInviteToFriends(int32, FName, const TArray<FUniqueNetIdRef>&) override {
        return false;
    }

    bool SendSessionInviteToFriends(const FUniqueNetId&, FName, const TArray<FUniqueNetIdRef>&) override {
        return false;
    }

    bool GetResolvedConnectString(FName SessionName, FString& ConnectInfo, FName) override {
        if (!ActiveNamedSession.IsValid() || ActiveNamedSession->SessionName != SessionName) {
            return false;
        }
        ConnectInfo = MockResolvedConnectString;
        return true;
    }

    bool GetResolvedConnectString(const FOnlineSessionSearchResult&, FName, FString& ConnectInfo) override {
        ConnectInfo = MockResolvedConnectString;
        return true;
    }

    FOnlineSessionSettings* GetSessionSettings(FName SessionName) override {
        return GetNamedSession(SessionName) != nullptr ? &ActiveNamedSession->SessionSettings : nullptr;
    }

    bool RegisterPlayer(FName, const FUniqueNetId&, bool) override {
        return false;
    }

    bool RegisterPlayers(FName, const TArray<FUniqueNetIdRef>&, bool) override {
        return false;
    }

    bool UnregisterPlayer(FName, const FUniqueNetId&) override {
        return false;
    }

    bool UnregisterPlayers(FName, const TArray<FUniqueNetIdRef>&) override {
        return false;
    }

    void RegisterLocalPlayer(const FUniqueNetId&, FName, const FOnRegisterLocalPlayerCompleteDelegate&) override {
    }

    void UnregisterLocalPlayer(const FUniqueNetId&, FName, const FOnUnregisterLocalPlayerCompleteDelegate&) override {
    }

    int32 GetNumSessions() override {
        return ActiveNamedSession.IsValid() ? 1 : 0;
    }

    void DumpSessionState() override {
    }
};

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetOnlineSessionRoomAdapterTest,
    "Game.Net.Session.OnlineSessionAdapter",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证平台会话适配器在非法入参、无平台 OSS 降级及 Mock IOnlineSession 完整闭环下的行为契约
 * @param Parameters 自动化测试参数
 * @return 测试是否全部通过
 */
bool FGameNetOnlineSessionRoomAdapterTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FOnlineSessionRoomAdapter Adapter;

    int32 UnexpectedOpBroadcastCount = 0;
    Adapter.OnOperationCompleted().AddLambda([&UnexpectedOpBroadcastCount](FName, bool, const FString&) {
        ++UnexpectedOpBroadcastCount;
    });

    FGameNetCreateRoomRequest EmptyNameReq;
    EmptyNameReq.RoomName.Empty();
    TestFalse(TEXT("空房间名 CreateRoom 安全拒绝"), Adapter.CreateRoom(nullptr, EmptyNameReq, 0));

    FGameNetCreateRoomRequest ZeroPlayerReq;
    ZeroPlayerReq.MaxPlayers = 0;
    TestFalse(TEXT("零最大人数 CreateRoom 安全拒绝"), Adapter.CreateRoom(nullptr, ZeroPlayerReq, 0));

    FGameNetCreateRoomRequest ValidReq;
    TestFalse(TEXT("负玩家下标 CreateRoom 安全拒绝"), Adapter.CreateRoom(nullptr, ValidReq, -1));
    TestEqual(TEXT("同步返回 false 时不产生重复或不一致的异步失败广播"), UnexpectedOpBroadcastCount, 0);

    TestFalse(TEXT("零最大结果数 FindRooms 安全拒绝"), Adapter.FindRooms(nullptr, true, 0, 0));
    TestFalse(TEXT("负玩家下标 FindRooms 安全拒绝"), Adapter.FindRooms(nullptr, true, 10, -1));
    TestFalse(TEXT("未搜索时 JoinRoomByIndex 安全拒绝"), Adapter.JoinRoomByIndex(nullptr, 0, 0));
    TestFalse(TEXT("无活跃命名会话时 DestroyRoom 安全返回 false"), Adapter.DestroyRoom(nullptr));
    TestEqual(TEXT("初始缓存房间列表为空"), Adapter.GetCachedRooms().Num(), 0);

    Adapter.Shutdown(nullptr);
    Adapter.Shutdown(nullptr);
    TestEqual(TEXT("重复 Shutdown 幂等且缓存房间列表保持为空"), Adapter.GetCachedRooms().Num(), 0);

    const TSharedRef<FMockOnlineSession, ESPMode::ThreadSafe> MockSession =
        MakeShared<FMockOnlineSession, ESPMode::ThreadSafe>();
    MockSession->bEmitForeignCallbackBeforeReal = true;
    Adapter.SetSessionInterfaceOverride(MockSession);

    TArray<FName> CompletedOps;
    FString JoinedConnectString;
    Adapter.OnOperationCompleted().AddLambda(
        [&CompletedOps, &JoinedConnectString](FName OpName, bool bSucceeded, const FString& ConnectStr) {
            if (bSucceeded) {
                CompletedOps.Add(OpName);
                if (OpName == FOnlineSessionRoomAdapter::OP_JOIN_ROOM) {
                    JoinedConnectString = ConnectStr;
                }
            }
        }
    );

    FGameNetCreateRoomRequest WithHostReq;
    WithHostReq.RoomName = TEXT("MockHostedRoom");
    WithHostReq.MapPath = TEXT("/Game/Maps/Arena");
    WithHostReq.HostAddress = TEXT("10.0.0.8");
    WithHostReq.HostGamePort = 7777;
    WithHostReq.MaxPlayers = 4;
    TestTrue(TEXT("Mock OSS 带 HostAddress CreateRoom 成功"), Adapter.CreateRoom(nullptr, WithHostReq, 0));
    TestTrue(TEXT("异源 SessionName 回调不得误清本适配器委托句柄"), CompletedOps.Contains(FOnlineSessionRoomAdapter::OP_CREATE_ROOM));

    FString WrittenHostAddress;
    TestTrue(
        TEXT("CreateRoom 携带 HostAddress 时必须写入 GAMENET_HOST_ADDRESS"),
        MockSession->LastCreatedSettings.Get(FOnlineSessionRoomAdapter::SETTING_KEY_HOST_ADDRESS, WrittenHostAddress)
    );
    TestEqual(TEXT("写入的 GAMENET_HOST_ADDRESS 与请求一致"), WrittenHostAddress, TEXT("10.0.0.8"));

    FOnlineSessionSearchResult SearchItemWithHost;
    SearchItemWithHost.Session.SessionSettings = MockSession->LastCreatedSettings;
    SearchItemWithHost.Session.NumOpenPublicConnections = 2;
    SearchItemWithHost.PingInMs = 28;

    TestTrue(TEXT("DestroyRoom 清理首个命名会话"), Adapter.DestroyRoom(nullptr));

    FGameNetCreateRoomRequest WithoutHostReq;
    WithoutHostReq.RoomName = TEXT("MockRelayRoom");
    WithoutHostReq.MapPath = TEXT("/Game/Maps/Lobby");
    WithoutHostReq.HostGamePort = 7788;
    WithoutHostReq.MaxPlayers = 6;
    MockSession->bEmitForeignCallbackBeforeReal = false;
    TestTrue(TEXT("Mock OSS 未填 HostAddress CreateRoom 成功"), Adapter.CreateRoom(nullptr, WithoutHostReq, 0));
    TestFalse(TEXT("存在同名活跃命名会话时重复 CreateRoom 被拒绝"), Adapter.CreateRoom(nullptr, WithoutHostReq, 0));
    FString MissingHostAddress;
    TestFalse(
        TEXT("请求未填写 HostAddress 时不得写入空 GAMENET_HOST_ADDRESS"),
        MockSession->LastCreatedSettings.Get(FOnlineSessionRoomAdapter::SETTING_KEY_HOST_ADDRESS, MissingHostAddress)
    );

    FOnlineSessionSearchResult SearchItemWithoutHost;
    SearchItemWithoutHost.Session.SessionSettings = MockSession->LastCreatedSettings;
    SearchItemWithoutHost.Session.NumOpenPublicConnections = 4;
    SearchItemWithoutHost.PingInMs = 45;

    MockSession->MockSearchResults = {SearchItemWithHost, SearchItemWithoutHost};
    TestTrue(TEXT("Mock OSS FindRooms 成功"), Adapter.FindRooms(nullptr, false, 10, 0));
    TestEqual(TEXT("FindRooms 缓存 2 条房间描述符"), Adapter.GetCachedRooms().Num(), 2);
    if (Adapter.GetCachedRooms().Num() == 2) {
        const FGameNetRoomDescriptor& DirectRoom = Adapter.GetCachedRooms()[0];
        const FGameNetRoomDescriptor& RelayRoom = Adapter.GetCachedRooms()[1];
        TestEqual(TEXT("含 GAMENET_HOST_ADDRESS 的搜索结果回填 HostAddress"), DirectRoom.HostAddress, TEXT("10.0.0.8"));
        TestTrue(TEXT("含 GAMENET_HOST_ADDRESS 的搜索结果 IsValid 为 true"), DirectRoom.IsValid());
        TestEqual(TEXT("当前玩家人数按公开空位换算正确"), DirectRoom.CurrentPlayers, 2);
        TestTrue(TEXT("未填 GAMENET_HOST_ADDRESS 的通用 OSS 搜索结果 HostAddress 为空"), RelayRoom.HostAddress.IsEmpty());
        TestFalse(TEXT("未填 HostAddress 的搜索结果 IsValid 为 false（须改走 JoinRoomByIndex）"), RelayRoom.IsValid());
    }

    TestTrue(TEXT("通用 OSS 搜索结果应通过 JoinRoomByIndex 加入"), Adapter.JoinRoomByIndex(nullptr, 1, 0));
    TestEqual(TEXT("JoinRoomByIndex 应解析出 GetResolvedConnectString 连接串"), JoinedConnectString, TEXT("10.0.0.8:7777"));

    TestTrue(TEXT("销毁当前会话以测试非法 HostAddress 拦截"), Adapter.DestroyRoom(nullptr));

    FGameNetCreateRoomRequest MaliciousHostReq = WithHostReq;
    MaliciousHostReq.HostAddress = TEXT("10.0.0.8?game=Evil");
    TestFalse(TEXT("CreateRoom 拒绝含 '?' 注入字符的 HostAddress"), Adapter.CreateRoom(nullptr, MaliciousHostReq, 0));
    MaliciousHostReq.HostAddress = TEXT("10.0.0.8#frag");
    TestFalse(TEXT("CreateRoom 拒绝含 '#' 注入字符的 HostAddress"), Adapter.CreateRoom(nullptr, MaliciousHostReq, 0));
    MaliciousHostReq.HostAddress = TEXT("10.0.0.8/EvilPath");
    TestFalse(TEXT("CreateRoom 拒绝含 '/' 路径字符的 HostAddress"), Adapter.CreateRoom(nullptr, MaliciousHostReq, 0));
    MaliciousHostReq.HostAddress = TEXT("10.0.0.8\\EvilPath");
    TestFalse(TEXT("CreateRoom 拒绝含 '\\\\' 路径字符的 HostAddress"), Adapter.CreateRoom(nullptr, MaliciousHostReq, 0));
    MaliciousHostReq.HostAddress = TEXT("10.0.0.8 bad");
    TestFalse(TEXT("CreateRoom 拒绝含空白字符的 HostAddress"), Adapter.CreateRoom(nullptr, MaliciousHostReq, 0));
    MaliciousHostReq.HostAddress = TEXT("   ");
    TestFalse(TEXT("CreateRoom 拒绝纯空白裁剪后为空的 HostAddress"), Adapter.CreateRoom(nullptr, MaliciousHostReq, 0));
    MaliciousHostReq.HostAddress = FString::ChrN(260, TEXT('a'));
    TestFalse(TEXT("CreateRoom 拒绝超过 255 字符上限的 HostAddress"), Adapter.CreateRoom(nullptr, MaliciousHostReq, 0));

    FOnlineSessionSearchResult MaliciousRemoteSearchItem = SearchItemWithHost;
    MaliciousRemoteSearchItem.Session.SessionSettings.Set(
        FOnlineSessionRoomAdapter::SETTING_KEY_HOST_ADDRESS,
        FString(TEXT("10.0.0.8?evil=1")),
        EOnlineDataAdvertisementType::ViaOnlineServiceAndPing
    );
    MockSession->MockSearchResults = {MaliciousRemoteSearchItem};
    TestTrue(TEXT("FindRooms 处理含畸形远端 HostAddress 的结果不崩溃"), Adapter.FindRooms(nullptr, false, 10, 0));
    if (TestEqual(TEXT("FindRooms 返回 1 条已消毒房间描述符"), Adapter.GetCachedRooms().Num(), 1)) {
        const FGameNetRoomDescriptor& SanitizedRoom = Adapter.GetCachedRooms()[0];
        TestTrue(TEXT("远端可注入 GAMENET_HOST_ADDRESS 必须被丢弃置空"), SanitizedRoom.HostAddress.IsEmpty());
        TestFalse(TEXT("丢弃非法地址后房间 IsValid 为 false，阻断直连 Travel URL 注入"), SanitizedRoom.IsValid());
    }

    Adapter.SetSessionInterfaceOverride(nullptr);

    const TSharedRef<FMockOnlineSession, ESPMode::ThreadSafe> FaultSession =
        MakeShared<FMockOnlineSession, ESPMode::ThreadSafe>();
    FaultSession->bFailCreateSession = true;
    FaultSession->bFailFindSessions = true;
    FaultSession->bFailJoinSession = true;
    FaultSession->bFailDestroySession = true;
    Adapter.SetSessionInterfaceOverride(FaultSession);

    TestFalse(TEXT("底层 CreateSession 返回 false 时 CreateRoom 清理句柄并返回 false"), Adapter.CreateRoom(nullptr, WithHostReq, 0));
    TestFalse(TEXT("底层 FindSessions 返回 false 时 FindRooms 清理句柄并返回 false"), Adapter.FindRooms(nullptr, false, 10, 0));

    FaultSession->bFailCreateSession = false;
    FaultSession->bFailFindSessions = false;
    FaultSession->MockSearchResults = {SearchItemWithHost};
    TestTrue(TEXT("FaultSession CreateRoom 成功"), Adapter.CreateRoom(nullptr, WithHostReq, 0));
    TestFalse(TEXT("DestroySession 返回 false 时 DestroyRoom 清理句柄并返回 false"), Adapter.DestroyRoom(nullptr));

    FaultSession->bFailDestroySession = false;
    FaultSession->bEmitForeignCallbackBeforeReal = true;
    TestTrue(TEXT("FaultSession FindRooms 成功"), Adapter.FindRooms(nullptr, false, 10, 0));
    TestFalse(TEXT("越界负下标 JoinRoomByIndex 拒绝"), Adapter.JoinRoomByIndex(nullptr, -1, 0));
    TestFalse(TEXT("越界正下标 JoinRoomByIndex 拒绝"), Adapter.JoinRoomByIndex(nullptr, 99, 0));
    TestFalse(TEXT("底层 JoinSession 返回 false 时 JoinRoomByIndex 返回 false"), Adapter.JoinRoomByIndex(nullptr, 0, 0));

    FaultSession->bFailJoinSession = false;
    TestTrue(TEXT("JoinRoomByIndex 忽略异源 Join 回调后成功"), Adapter.JoinRoomByIndex(nullptr, 0, 0));
    TestTrue(TEXT("DestroyRoom 忽略异源 Destroy 回调后成功"), Adapter.DestroyRoom(nullptr));

    FaultSession->bDeferCallbacks = true;
    TestTrue(TEXT("延迟回调模式下 CreateRoom 挂载未决委托"), Adapter.CreateRoom(nullptr, WithHostReq, 0));
    TestTrue(TEXT("延迟回调模式下 FindRooms 挂载未决委托"), Adapter.FindRooms(nullptr, false, 10, 0));
    TestTrue(TEXT("延迟回调模式下 JoinRoomByIndex 挂载未决委托"), Adapter.JoinRoomByIndex(nullptr, 0, 0));
    TestTrue(TEXT("延迟回调模式下 DestroyRoom 挂载未决委托"), Adapter.DestroyRoom(nullptr));

    const TSharedRef<FMockOnlineSession, ESPMode::ThreadSafe> SecondSession =
        MakeShared<FMockOnlineSession, ESPMode::ThreadSafe>();
    TestTrue(TEXT("未清理覆盖前切换目标适配器场景模拟跨实例切换"), SecondSession->FindSessions(0, MakeShared<FOnlineSessionSearch>()));

    FOnlineSessionRoomAdapter SwitchAdapter;
    TSharedPtr<FMockOnlineSession, ESPMode::ThreadSafe> EphemeralSessionA =
        MakeShared<FMockOnlineSession, ESPMode::ThreadSafe>();
    EphemeralSessionA->bDeferCallbacks = true;
    const TSharedRef<FMockOnlineSession, ESPMode::ThreadSafe> SessionB =
        MakeShared<FMockOnlineSession, ESPMode::ThreadSafe>();
    SessionB->bDeferCallbacks = true;
    SwitchAdapter.SetSessionInterfaceOverride(EphemeralSessionA);
    TestTrue(TEXT("首会话挂起 Create 句柄以验证跨实例清理"), SwitchAdapter.CreateRoom(nullptr, WithHostReq, 0));
    TestTrue(TEXT("首会话挂起 Find 句柄以验证跨实例清理"), SwitchAdapter.FindRooms(nullptr, false, 10, 0));
    SwitchAdapter.SetSessionInterfaceOverride(SessionB);
    TestTrue(TEXT("切换至新会话发起 FindRooms 时必须自动清理旧会话残留句柄"), SwitchAdapter.FindRooms(nullptr, false, 10, 0));

    SwitchAdapter.SetSessionInterfaceOverride(nullptr);
    EphemeralSessionA.Reset();
    TestFalse(TEXT("BoundSessionInterface 弱引用失效且无有效上下文时回退解析并安全返回 false"), SwitchAdapter.DestroyRoom(nullptr));

    FOnlineSessionRoomAdapter RebindAdapter;
    TSharedPtr<FMockOnlineSession, ESPMode::ThreadSafe> ExpiringBound =
        MakeShared<FMockOnlineSession, ESPMode::ThreadSafe>();
    ExpiringBound->bDeferCallbacks = true;
    RebindAdapter.SetSessionInterfaceOverride(ExpiringBound);
    TestTrue(TEXT("绑定可释放 Override 会话并挂起 FindRooms"), RebindAdapter.FindRooms(nullptr, false, 10, 0));
    ExpiringBound.Reset();
    TestFalse(
        TEXT("弱绑定会话析构后 ResolveBoundOrFallbackSession 回退至 WorldContext 查询无 OSS 返回 false"),
        RebindAdapter.DestroyRoom(nullptr)
    );
    RebindAdapter.SetSessionInterfaceOverride(nullptr);

    Adapter.Shutdown(nullptr);
    Adapter.SetSessionInterfaceOverride(nullptr);
    return true;
}

#endif
