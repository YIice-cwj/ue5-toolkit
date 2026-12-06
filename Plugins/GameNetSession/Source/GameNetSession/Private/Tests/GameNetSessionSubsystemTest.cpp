/**
 * @file GameNetSessionSubsystemTest.cpp
 * @brief 房间会话门面子系统（UGameNetSessionSubsystem）生命周期、跨实例局域网发现编排与状态机测试
 */

#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"

#if WITH_AUTOMATION_TESTS

#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Interfaces/OnlineSessionInterface.h"
#include "Online/OnlineSessionRoomAdapter.h"
#include "OnlineSessionSettings.h"
#include "System/GameNetSessionSubsystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetSessionSubsystemTest,
    "Game.Net.Session.Subsystem",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证会话门面子系统 GetPtr 多上下文支持、跨实例局域网发现与动态更新编排及无 OSS 安全降级
 * @param Parameters 自动化测试参数
 * @return 测试是否全部通过
 */
bool FGameNetSessionSubsystemTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* HostGI = NewObject<UGameInstance>(GEngine);
    HostGI->InitializeStandalone(FName(TEXT("GameNetSessionHostTestWorld")));

    UGameInstance* ClientGI = NewObject<UGameInstance>(GEngine);
    ClientGI->InitializeStandalone(FName(TEXT("GameNetSessionClientTestWorld")));

    UGameNetSessionSubsystem& HostSession = UGameNetSessionSubsystem::Get(HostGI);
    UGameNetSessionSubsystem& ClientSession = UGameNetSessionSubsystem::Get(ClientGI->GetWorld());
    TestNull(TEXT("空对象查询会话子系统返回 nullptr"), UGameNetSessionSubsystem::GetPtr(nullptr));
    TestEqual(
        TEXT("通过 UGameInstanceSubsystem 指针也能正确反查同实例会话子系统"),
        UGameNetSessionSubsystem::GetPtr(&HostSession),
        &HostSession
    );
    TestEqual(TEXT("初始会话状态为 Idle"), HostSession.GetSessionState(), EGameNetSessionState::Idle);

    int32 ClientStateChanges = 0;
    int32 HostStateChanges = 0;
    ClientSession.OnSessionStateChangedNative.AddLambda([&ClientStateChanges](EGameNetSessionState) {
        ++ClientStateChanges;
    });
    HostSession.OnSessionStateChangedNative.AddLambda([&HostStateChanges](EGameNetSessionState) {
        ++HostStateChanges;
    });

    FGameNetRoomDescriptor DummyRoom;
    DummyRoom.HostAddress = TEXT("192.168.1.25");
    DummyRoom.HostGamePort = 8888;
    TestFalse(TEXT("无本地 PlayerController 时 TravelToRoom 安全返回 false"), ClientSession.TravelToRoom(DummyRoom));
    TestEqual(TEXT("同步失败的 TravelToRoom 保持原 Idle 状态"), ClientSession.GetSessionState(), EGameNetSessionState::Idle);
    TestEqual(TEXT("Idle 态同步失败 TravelToRoom 必须产生 0 次虚假状态变更广播"), ClientStateChanges, 0);
    TestFalse(TEXT("非法地图路径 TravelToListenServer 安全返回 false"), HostSession.TravelToListenServer(TEXT(""), 7777));

    FGameNetCreateRoomRequest BadReq;
    BadReq.RoomName.Empty();
    TestFalse(TEXT("CreateOnlineRoom 非法参数安全返回 false"), HostSession.CreateOnlineRoom(BadReq, 0));
    TestEqual(TEXT("CreateOnlineRoom 失败后状态安全回滚为 Idle"), HostSession.GetSessionState(), EGameNetSessionState::Idle);
    TestEqual(TEXT("CreateOnlineRoom 同步拒绝必须产生 0 次虚假状态广播"), HostStateChanges, 0);
    TestFalse(TEXT("FindOnlineRooms 非法条数安全返回 false"), ClientSession.FindOnlineRooms(true, 0, 0));
    TestEqual(TEXT("FindOnlineRooms 失败后状态安全回滚为 Idle"), ClientSession.GetSessionState(), EGameNetSessionState::Idle);
    TestFalse(TEXT("JoinOnlineRoomByIndex 越界下标安全返回 false"), ClientSession.JoinOnlineRoomByIndex(0, 0));
    TestEqual(TEXT("Find/Join 同步拒绝均必须产生 0 次虚假状态广播"), ClientStateChanges, 0);
    TestFalse(TEXT("DestroyOnlineRoom 无活跃命名会话安全返回 false"), HostSession.DestroyOnlineRoom());
    TestEqual(TEXT("无在线搜索结果时返回空数组"), ClientSession.GetOnlineSearchResults().Num(), 0);
    TestEqual(TEXT("无在线搜索结果时返回空引用"), ClientSession.GetOnlineSearchResultsRef().Num(), 0);

    FGameNetCreateRoomRequest LanReq;
    LanReq.RoomName = TEXT("SubsystemLanRoom");
    LanReq.MapPath = TEXT("/Engine/Maps/Entry");
    LanReq.HostGamePort = 18888;
    LanReq.MaxPlayers = 6;

    TestTrue(TEXT("子系统启动局域网房间广播成功"), HostSession.HostLanRoom(LanReq, 0, TEXT("127.0.0.1")));
    TestEqual(TEXT("房主会话状态切换至 Hosting"), HostSession.GetSessionState(), EGameNetSessionState::Hosting);

    TestTrue(TEXT("子系统启动局域网发现成功"), ClientSession.StartLanDiscovery(0, TEXT("127.0.0.1")));
    TestEqual(TEXT("客户端会话状态切换至 Searching"), ClientSession.GetSessionState(), EGameNetSessionState::Searching);
    const int32 ChangesBeforeSearchingTravelFail = ClientStateChanges;
    TestFalse(TEXT("Searching 态下同步失败的 TravelToRoom 返回 false"), ClientSession.TravelToRoom(DummyRoom));
    TestEqual(TEXT("Searching 态下失败 TravelToRoom 保持原 Searching 状态且不破坏信标"), ClientSession.GetSessionState(), EGameNetSessionState::Searching);
    TestEqual(
        TEXT("Searching 态下同步失败 TravelToRoom 必须产生 0 次 Joining->Searching 虚假双广播"),
        ClientStateChanges,
        ChangesBeforeSearchingTravelFail
    );

    TestTrue(
        TEXT("客户端子系统发出探测包成功"),
        ClientSession.SendLanDiscoveryProbe(TEXT("127.0.0.1"), HostSession.GetLanBeaconBoundPort())
    );

    TestTrue(TEXT("房主信标收到探测"), HostSession.WaitForLanBeaconData(1.0));
    HostSession.Tick(0.01f);

    TestTrue(TEXT("客户端信标收到房间宣告"), ClientSession.WaitForLanBeaconData(1.0));
    ClientSession.Tick(0.02f);

    const TArray<FGameNetRoomDescriptor> Rooms = ClientSession.GetDiscoveredLanRooms();
    TestEqual(TEXT("客户端子系统查询到 1 个局域网房间"), Rooms.Num(), 1);
    TArray<FGameNetRoomDescriptor> ReusableRooms;
    ClientSession.GetDiscoveredLanRoomsTo(ReusableRooms);
    TestEqual(TEXT("客户端子系统复用接口查询到 1 个局域网房间"), ReusableRooms.Num(), 1);
    if (Rooms.Num() == 1) {
        TestEqual(TEXT("子系统房间名一致"), Rooms[0].RoomName, TEXT("SubsystemLanRoom"));
        TestEqual(TEXT("子系统最大人数一致"), Rooms[0].MaxPlayers, 6);

        FGameNetRoomDescriptor UpdatedRoom = Rooms[0];
        UpdatedRoom.CurrentPlayers = 4;
        TestTrue(TEXT("子系统合法更新房主信息返回 true"), HostSession.UpdateLanHostedRoom(UpdatedRoom));

        FGameNetRoomDescriptor InvalidUpdatedRoom = UpdatedRoom;
        InvalidUpdatedRoom.CurrentPlayers = 99;
        TestFalse(TEXT("子系统人数超限更新房主信息被安全拒绝"), HostSession.UpdateLanHostedRoom(InvalidUpdatedRoom));

        TestFalse(TEXT("Hosting 状态下发起非法在线建房安全返回 false"), HostSession.CreateOnlineRoom(BadReq, 0));
        TestEqual(TEXT("非法在线建房拒绝后仍保持 Hosting 状态不破坏"), HostSession.GetSessionState(), EGameNetSessionState::Hosting);

        TestTrue(
            TEXT("房主子系统主动单播刷新宣告成功"),
            HostSession.BroadcastLanAnnouncement(TEXT("127.0.0.1"), ClientSession.GetLanBeaconBoundPort())
        );
        TestTrue(TEXT("客户端信标收到更新后的宣告"), ClientSession.WaitForLanBeaconData(1.0));
        ClientSession.Tick(0.01f);
        ClientSession.GetDiscoveredLanRoomsTo(ReusableRooms);
        TestEqual(TEXT("更新宣告后房间数保持 1"), ReusableRooms.Num(), 1);
        TestEqual(TEXT("客户端收到房主刷新后的当前人数 4"), ReusableRooms[0].CurrentPlayers, 4);
    }

    HostSession.StopLanSession();
    ClientSession.Tick(9.0f);
    TestEqual(TEXT("超时 9 秒后客户端过期剔除已失联的局域网房间"), ClientSession.GetDiscoveredLanRooms().Num(), 0);
    ClientSession.StopLanSession();
    TestEqual(TEXT("停止后房主会话状态归位 Idle"), HostSession.GetSessionState(), EGameNetSessionState::Idle);
    TestEqual(TEXT("停止后客户端会话状态归位 Idle"), ClientSession.GetSessionState(), EGameNetSessionState::Idle);

    HostGI->Shutdown();
    ClientGI->Shutdown();
    return true;
}

namespace {

/**
 * @brief 子系统级离线 Mock IOnlineSession，用于覆盖 Create/Find/Join/Destroy 完整状态机与委托回调
 */
class FSubsystemMockOnlineSession final : public IOnlineSession {
public:
    TUniquePtr<FNamedOnlineSession> ActiveSession;
    TArray<FOnlineSessionSearchResult> SearchResults;
    bool bForceFailCompletion{false};
    bool bDeferCallbacks{false};

    FNamedOnlineSession* AddNamedSession(FName SessionName, const FOnlineSessionSettings& SessionSettings) override {
        ActiveSession = MakeUnique<FNamedOnlineSession>(SessionName, SessionSettings);
        return ActiveSession.Get();
    }

    FNamedOnlineSession* AddNamedSession(FName SessionName, const FOnlineSession& Session) override {
        ActiveSession = MakeUnique<FNamedOnlineSession>(SessionName, Session);
        return ActiveSession.Get();
    }

    FUniqueNetIdPtr CreateSessionIdFromString(const FString&) override {
        return nullptr;
    }

    FNamedOnlineSession* GetNamedSession(FName SessionName) override {
        return (ActiveSession.IsValid() && ActiveSession->SessionName == SessionName) ? ActiveSession.Get() : nullptr;
    }

    void RemoveNamedSession(FName SessionName) override {
        if (ActiveSession.IsValid() && ActiveSession->SessionName == SessionName) {
            ActiveSession.Reset();
        }
    }

    bool HasPresenceSession() override {
        return false;
    }

    EOnlineSessionState::Type GetSessionState(FName SessionName) const override {
        return (ActiveSession.IsValid() && ActiveSession->SessionName == SessionName)
            ? ActiveSession->SessionState
            : EOnlineSessionState::NoSession;
    }

    bool CreateSession(int32, FName SessionName, const FOnlineSessionSettings& NewSessionSettings) override {
        ActiveSession = MakeUnique<FNamedOnlineSession>(SessionName, NewSessionSettings);
        if (!bDeferCallbacks) {
            TriggerOnCreateSessionCompleteDelegates(SessionName, !bForceFailCompletion);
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
        RemoveNamedSession(SessionName);
        if (!bDeferCallbacks) {
            TriggerOnDestroySessionCompleteDelegates(SessionName, !bForceFailCompletion);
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
        SearchSettings->SearchResults = SearchResults;
        SearchSettings->SearchState = EOnlineAsyncTaskState::Done;
        TriggerOnFindSessionsCompleteDelegates(!bForceFailCompletion);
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
        ActiveSession = MakeUnique<FNamedOnlineSession>(SessionName, DesiredSession.Session);
        TriggerOnJoinSessionCompleteDelegates(
            SessionName,
            bForceFailCompletion ? EOnJoinSessionCompleteResult::UnknownError : EOnJoinSessionCompleteResult::Success
        );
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

    bool GetResolvedConnectString(FName, FString& ConnectInfo, FName) override {
        ConnectInfo = TEXT("10.1.2.3:7777");
        return true;
    }

    bool GetResolvedConnectString(const FOnlineSessionSearchResult&, FName, FString& ConnectInfo) override {
        ConnectInfo = TEXT("10.1.2.3:7777");
        return true;
    }

    FOnlineSessionSettings* GetSessionSettings(FName) override {
        return nullptr;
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

    void RegisterLocalPlayer(
        const FUniqueNetId&,
        FName,
        const FOnRegisterLocalPlayerCompleteDelegate&
    ) override {
    }

    void UnregisterLocalPlayer(
        const FUniqueNetId&,
        FName,
        const FOnUnregisterLocalPlayerCompleteDelegate&
    ) override {
    }

    int32 GetNumSessions() override {
        return ActiveSession.IsValid() ? 1 : 0;
    }

    void DumpSessionState() override {
    }
};

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetSessionSubsystemOnlineFlowTest,
    "Game.Net.Session.SubsystemOnlineFlow",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 通过 SetOnlineSessionInterfaceOverride 离线验证子系统在线创建/搜索/加入/销毁完整状态流转与边界
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameNetSessionSubsystemOnlineFlowTest::RunTest([[maybe_unused]] const FString& Parameters) {
    USceneComponent* OrphanObj = NewObject<USceneComponent>(GetTransientPackage());
    TestNull(TEXT("无 World 的孤立 UObject 查询 GetPtr 返回 nullptr"), UGameNetSessionSubsystem::GetPtr(OrphanObj));

    UGameInstance* SessionGI = NewObject<UGameInstance>(GEngine);
    SessionGI->InitializeStandalone(FName(TEXT("GameNetSessionOnlineFlowWorld")));
    UGameNetSessionSubsystem& Session = UGameNetSessionSubsystem::Get(SessionGI);

    const TSharedRef<FSubsystemMockOnlineSession, ESPMode::ThreadSafe> MockOss =
        MakeShared<FSubsystemMockOnlineSession, ESPMode::ThreadSafe>();
    Session.SetOnlineSessionInterfaceOverride(MockOss);

    FGameNetCreateRoomRequest BadPortReq;
    BadPortReq.RoomName = TEXT("InvalidPortLan");
    BadPortReq.HostGamePort = 0;
    TestFalse(TEXT("非法端口 HostLanRoom 启动失败且状态保持 Idle"), Session.HostLanRoom(BadPortReq, 0, TEXT("127.0.0.1")));
    TestEqual(TEXT("HostLanRoom 失败后状态保持 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);
    TestFalse(TEXT("非法绑定 IP StartLanDiscovery 失败"), Session.StartLanDiscovery(0, TEXT("999.999.999.999")));
    TestEqual(TEXT("StartLanDiscovery 失败后状态保持 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);

    FGameNetCreateRoomRequest OnlineReq;
    OnlineReq.RoomName = TEXT("MockOnlineRoom");
    OnlineReq.MapPath = TEXT("/Engine/Maps/Entry");
    OnlineReq.HostAddress = TEXT("10.1.2.3");
    OnlineReq.HostGamePort = 7777;
    OnlineReq.MaxPlayers = 4;

    TestTrue(TEXT("在线创建房间成功完成"), Session.CreateOnlineRoom(OnlineReq, 0));
    TestEqual(TEXT("在线创建成功状态迁至 Hosting"), Session.GetSessionState(), EGameNetSessionState::Hosting);

    FOnlineSessionSearchResult Entry;
    Entry.Session.SessionSettings = MockOss->ActiveSession->SessionSettings;
    Entry.Session.NumOpenPublicConnections = 2;
    MockOss->SearchResults = {Entry};

    TestTrue(TEXT("DestroyOnlineRoom 成功销毁当前会话"), Session.DestroyOnlineRoom());
    TestEqual(TEXT("在线销毁成功状态归位 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);

    TestTrue(TEXT("在线搜索房间成功完成"), Session.FindOnlineRooms(false, 10, 0));
    TestEqual(TEXT("搜索完成后状态归位 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);
    TestEqual(TEXT("GetOnlineSearchResults 返回 1 个匹配房间"), Session.GetOnlineSearchResults().Num(), 1);

    TestTrue(TEXT("通过搜索结果下标加入在线房间成功完成"), Session.JoinOnlineRoomByIndex(0, 0));
    TestEqual(TEXT("加入完成回调后状态重置为 Joining 或根据连接串处理"), Session.GetSessionState(), EGameNetSessionState::Idle);
    TestFalse(
        TEXT("搜索结果无本地 PC 时 TravelToRoom 安全返回 false"),
        Session.TravelToRoom(Session.GetOnlineSearchResultsRef()[0])
    );

    if (UWorld* SessionWorld = SessionGI->GetWorld()) {
        APlayerController* LocalPC = SessionWorld->SpawnActor<APlayerController>();
        if (TestNotNull(TEXT("在线跳转闭环测试生成本地 PlayerController 成功"), LocalPC)) {
            ULocalPlayer* LocalPlayer = NewObject<ULocalPlayer>(GEngine);
            SessionGI->AddLocalPlayer(LocalPlayer, FPlatformUserId::CreateFromInternalId(0));
            LocalPC->SetPlayer(LocalPlayer);
            LocalPlayer->PlayerController = LocalPC;
            SessionWorld->AddController(LocalPC);

            TestTrue(TEXT("销毁先前加入的命名会话以便验证带本地 PC 的完整跳转加入"), Session.DestroyOnlineRoom());
            TestTrue(TEXT("重新搜索以便带本地 PC 加入"), Session.FindOnlineRooms(false, 10, 0));
            TestTrue(TEXT("持有本地 PC 时 JoinOnlineRoomByIndex 全链路成功"), Session.JoinOnlineRoomByIndex(0, 0));
            TestTrue(
                TEXT("持有本地 PC 时 TravelToRoom 成功触发跳转"),
                Session.TravelToRoom(Session.GetOnlineSearchResultsRef()[0])
            );

            LocalPlayer->PlayerController = nullptr;
            LocalPC->Player = nullptr;
            SessionGI->RemoveLocalPlayer(LocalPlayer);
        }
    }

    Session.StopLanSession();
    TestEqual(TEXT("未启动发现时 StopLanSession 后状态保持 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);
    Session.Tick(10.0f);

    MockOss->bForceFailCompletion = true;
    TestTrue(TEXT("失败注入销毁前重设 Idle 后测试 Create 失败回调"), Session.DestroyOnlineRoom());
    TestEqual(TEXT("Destroy 失败回调将状态置回 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);
    TestTrue(TEXT("CreateOnlineRoom 异步失败回调路径执行"), Session.CreateOnlineRoom(OnlineReq, 0));
    TestEqual(TEXT("Create 失败回调将状态置回 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);
    TestTrue(TEXT("FindOnlineRooms 异步失败回调路径执行"), Session.FindOnlineRooms(false, 10, 0));
    TestEqual(TEXT("Find 失败回调将状态置回 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);
    MockOss->bForceFailCompletion = false;
    TestTrue(TEXT("重新搜索填充结果"), Session.FindOnlineRooms(false, 10, 0));
    MockOss->bForceFailCompletion = true;
    TestTrue(TEXT("JoinOnlineRoomByIndex 异步失败回调路径执行"), Session.JoinOnlineRoomByIndex(0, 0));
    TestEqual(TEXT("Join 失败回调将状态置回 Idle"), Session.GetSessionState(), EGameNetSessionState::Idle);

    MockOss->ActiveSession.Reset();
    MockOss->bForceFailCompletion = false;
    MockOss->bDeferCallbacks = true;
    EGameNetSessionState DeferredObservedState = EGameNetSessionState::Idle;
    int32 DeferredStateChangeCount = 0;
    const FDelegateHandle DeferredHandle = Session.OnSessionStateChangedNative.AddLambda(
        [&DeferredObservedState, &DeferredStateChangeCount](EGameNetSessionState NewState) {
            DeferredObservedState = NewState;
            ++DeferredStateChangeCount;
        }
    );
    TestTrue(TEXT("延迟 OSS 回调模式下 CreateOnlineRoom 立即进入 Creating 过渡态"), Session.CreateOnlineRoom(OnlineReq, 0));
    TestEqual(TEXT("延迟过渡期间单次触发 Creating 状态广播"), DeferredStateChangeCount, 1);
    TestEqual(TEXT("延迟过渡期间当前状态应为 Creating"), DeferredObservedState, EGameNetSessionState::Creating);
    MockOss->TriggerOnCreateSessionCompleteDelegates(FOnlineSessionRoomAdapter::DEFAULT_SESSION_NAME, true);
    TestEqual(TEXT("异步创建完成回调触发后状态迁至 Hosting"), Session.GetSessionState(), EGameNetSessionState::Hosting);
    MockOss->bDeferCallbacks = false;
    TestTrue(TEXT("清理延迟创建的命名会话"), Session.DestroyOnlineRoom());
    Session.OnSessionStateChangedNative.Remove(DeferredHandle);

    Session.SetOnlineSessionInterfaceOverride(nullptr);
    SessionGI->Shutdown();
    return true;
}

#endif
