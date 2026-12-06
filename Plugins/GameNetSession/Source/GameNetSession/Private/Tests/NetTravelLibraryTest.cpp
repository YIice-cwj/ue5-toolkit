/**
 * @file NetTravelLibraryTest.cpp
 * @brief 联机地图跳转 URL 防选项注入组装与执行工具库（UNetTravelLibrary）单元测试
 */

#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"

#if WITH_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Travel/NetTravelLibrary.h"
#include "Types/NetErrorCodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNetTravelLibraryTest,
    "Game.Net.Session.TravelLibrary",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 ListenServer 与 Client Travel URL 组装、?/#///\\ 选项注入防御及统一 NetErrorCodes 错误返回
 * @param Parameters 自动化测试参数
 * @return 测试是否全部通过
 */
bool FGameNetTravelLibraryTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TestEqual(
        TEXT("构造标准 ListenServer URL"),
        UNetTravelLibrary::BuildListenServerTravelUrl(TEXT("/Game/Maps/Lobby"), 7777, TEXT("?MaxPlayers=4")),
        TEXT("/Game/Maps/Lobby?listen?port=7777?MaxPlayers=4")
    );
    TestTrue(
        TEXT("空白地图路径拒绝生成 ListenServer URL"),
        UNetTravelLibrary::BuildListenServerTravelUrl(TEXT("   "), 7777).IsEmpty()
    );
    TestTrue(
        TEXT("含空白注入字符的地图路径被安全拦截"),
        UNetTravelLibrary::BuildListenServerTravelUrl(TEXT("/Game/Maps/Lobby ?hack=1"), 7777).IsEmpty()
    );
    TestTrue(
        TEXT("含 '?' 选项注入字符的地图路径被安全拦截"),
        UNetTravelLibrary::BuildListenServerTravelUrl(TEXT("/Game/Maps/Lobby?game=Evil"), 7777).IsEmpty()
    );
    TestTrue(
        TEXT("含 '#' 片段注入字符的地图路径被安全拦截"),
        UNetTravelLibrary::BuildListenServerTravelUrl(TEXT("/Game/Maps/Lobby#anchor"), 7777).IsEmpty()
    );
    TestTrue(
        TEXT("含空白字符的附加选项被安全拦截"),
        UNetTravelLibrary::BuildListenServerTravelUrl(TEXT("/Game/Maps/Lobby"), 7777, TEXT("opt=1 bad=2")).IsEmpty()
    );
    TestTrue(
        TEXT("非法监听端口拒绝生成 ListenServer URL"),
        UNetTravelLibrary::BuildListenServerTravelUrl(TEXT("/Game/Maps/Lobby"), 0).IsEmpty()
    );

    FGameNetRoomDescriptor TravelRoom;
    TravelRoom.HostAddress = TEXT("192.168.1.25");
    TravelRoom.HostGamePort = 8888;
    TestEqual(
        TEXT("构造标准客户端 Travel URL"),
        UNetTravelLibrary::BuildClientTravelUrl(TravelRoom, TEXT("token=abc123")),
        TEXT("192.168.1.25:8888?token=abc123")
    );

    FGameNetRoomDescriptor BadTravelRoom = TravelRoom;
    BadTravelRoom.HostAddress = TEXT("192.168.1.25\nmalicious");
    TestTrue(TEXT("含控制字符的主机地址被拒绝"), UNetTravelLibrary::BuildClientTravelUrl(BadTravelRoom).IsEmpty());

    BadTravelRoom.HostAddress = TEXT("192.168.1.25?game=Evil");
    TestTrue(TEXT("含 '?' 注入字符的主机地址被拒绝"), UNetTravelLibrary::BuildClientTravelUrl(BadTravelRoom).IsEmpty());

    BadTravelRoom.HostAddress = TEXT("192.168.1.25#frag");
    TestTrue(TEXT("含 '#' 注入字符的主机地址被拒绝"), UNetTravelLibrary::BuildClientTravelUrl(BadTravelRoom).IsEmpty());

    BadTravelRoom.HostAddress = TEXT("192.168.1.25/EvilMap");
    TestTrue(TEXT("含 '/' 路径注入字符的主机地址被拒绝"), UNetTravelLibrary::BuildClientTravelUrl(BadTravelRoom).IsEmpty());

    BadTravelRoom.HostAddress = TEXT("192.168.1.25\\EvilMap");
    TestTrue(TEXT("含 '\\\\' 路径注入字符的主机地址被拒绝"), UNetTravelLibrary::BuildClientTravelUrl(BadTravelRoom).IsEmpty());

    const TGameStatusResult<void> MissingWorldRes =
        UNetTravelLibrary::ExecuteListenServerTravel(nullptr, TEXT("/Game/Maps/Lobby"), 7777);
    TestTrue(TEXT("空世界指针调用 ExecuteListenServerTravel 安全返回失败态"), MissingWorldRes.IsFailure());
    TestEqual(TEXT("错误归属 Game::ModuleId::Net"), MissingWorldRes.GetError().ModuleId, Game::ModuleId::Net);
    TestEqual(
        TEXT("空世界错误码为 TravelInvalidArgument"),
        MissingWorldRes.GetError().ErrorCode,
        Game::NetErrorCodes::TravelInvalidArgument
    );

    const TGameStatusResult<void> MissingClientWorldRes =
        UNetTravelLibrary::ExecuteClientRoomTravel(nullptr, TravelRoom);
    TestTrue(TEXT("空世界指针调用 ExecuteClientRoomTravel 安全返回失败态"), MissingClientWorldRes.IsFailure());
    TestEqual(
        TEXT("客户端空世界错误码为 TravelInvalidArgument"),
        MissingClientWorldRes.GetError().ErrorCode,
        Game::NetErrorCodes::TravelInvalidArgument
    );

    const TGameStatusResult<void> EmptyConnectRes =
        UNetTravelLibrary::ExecuteConnectStringTravel(nullptr, TEXT(""));
    TestTrue(TEXT("空连接串调用 ExecuteConnectStringTravel 安全返回失败态"), EmptyConnectRes.IsFailure());
    TestEqual(
        TEXT("错误归属 Game::ModuleId::Net"),
        EmptyConnectRes.GetError().ModuleId,
        Game::ModuleId::Net
    );

    TestEqual(
        TEXT("FGameNetRoomDescriptor::GetConnectUrl 组装标准连接串"),
        TravelRoom.GetConnectUrl(),
        FString(TEXT("192.168.1.25:8888"))
    );

    UGameInstance* TravelGI = NewObject<UGameInstance>(GEngine);
    TravelGI->InitializeStandalone(FName(TEXT("GameNetTravelTestWorld")));
    UWorld* TravelWorld = TravelGI->GetWorld();
    TestNotNull(TEXT("Travel 测试世界有效"), TravelWorld);
    if (TravelWorld != nullptr) {
        TestTrue(
            TEXT("有效世界配合空地图路径 ExecuteListenServerTravel 返回失败态"),
            UNetTravelLibrary::ExecuteListenServerTravel(TravelWorld, TEXT(""), 7777).IsFailure()
        );
        TestTrue(
            TEXT("有效世界配合合法地图 ExecuteListenServerTravel 执行 ServerTravel"),
            UNetTravelLibrary::ExecuteListenServerTravel(TravelWorld, TEXT("/Engine/Maps/Entry"), 7777).IsSuccess()
        );
        TestTrue(
            TEXT("有效世界配合非法注入 Room 调用 ExecuteClientRoomTravel 被拦截"),
            UNetTravelLibrary::ExecuteClientRoomTravel(TravelWorld, BadTravelRoom).IsFailure()
        );

        const TGameStatusResult<void> MissingPcClientRes =
            UNetTravelLibrary::ExecuteClientRoomTravel(TravelWorld, TravelRoom);
        TestTrue(TEXT("无本地 PC 时 ExecuteClientRoomTravel 返回 TravelExecutionFailed"), MissingPcClientRes.IsFailure());
        if (MissingPcClientRes.IsFailure()) {
            TestEqual(
                TEXT("缺少 PC 错误码精确"),
                MissingPcClientRes.GetError().ErrorCode,
                Game::NetErrorCodes::TravelExecutionFailed
            );
        }

        const TGameStatusResult<void> BadConnectStrRes =
            UNetTravelLibrary::ExecuteConnectStringTravel(TravelWorld, TEXT("127.0.0.1:7777?inject=1"));
        TestTrue(TEXT("带注入字符 ConnectString 被安全拒绝"), BadConnectStrRes.IsFailure());

        const TGameStatusResult<void> MissingPcConnectRes =
            UNetTravelLibrary::ExecuteConnectStringTravel(TravelWorld, TEXT("127.0.0.1:7777"));
        TestTrue(TEXT("无本地 PC 时 ExecuteConnectStringTravel 返回 TravelMissingLocalController"), MissingPcConnectRes.IsFailure());

        APlayerController* LocalPC = TravelWorld->SpawnActor<APlayerController>();
        if (TestNotNull(TEXT("生成本地 PlayerController 成功"), LocalPC)) {
            ULocalPlayer* LocalPlayer = NewObject<ULocalPlayer>(GEngine);
            TravelGI->AddLocalPlayer(LocalPlayer, FPlatformUserId::CreateFromInternalId(0));
            LocalPC->SetPlayer(LocalPlayer);
            LocalPlayer->PlayerController = LocalPC;
            TravelWorld->AddController(LocalPC);
            TestTrue(
                TEXT("持有本地 PC 时 ExecuteClientRoomTravel 成功发起 ClientTravel"),
                UNetTravelLibrary::ExecuteClientRoomTravel(TravelWorld, TravelRoom).IsSuccess()
            );
            TestTrue(
                TEXT("持有本地 PC 时 ExecuteConnectStringTravel 成功发起 ClientTravel"),
                UNetTravelLibrary::ExecuteConnectStringTravel(TravelWorld, TEXT("127.0.0.1:7777")).IsSuccess()
            );
            LocalPlayer->PlayerController = nullptr;
            LocalPC->Player = nullptr;
            TravelGI->RemoveLocalPlayer(LocalPlayer);
        }
    }
    TravelGI->Shutdown();

    FGameNetRoomDescriptor EmptyHostRoom = TravelRoom;
    EmptyHostRoom.HostAddress.Empty();
    TestTrue(
        TEXT("空 HostAddress 客户端 URL 组装返回空串"),
        UNetTravelLibrary::BuildClientTravelUrl(EmptyHostRoom).IsEmpty()
    );
    TestTrue(
        TEXT("含非法注入 ExtraOptions 的客户端 URL 组装返回空串"),
        UNetTravelLibrary::BuildClientTravelUrl(TravelRoom, TEXT("bad option=1")).IsEmpty()
    );

    if (UWorld* BareWorld = UWorld::CreateWorld(EWorldType::Game, false, FName(TEXT("NetTravelBareWorld")))) {
        TestTrue(
            TEXT("无 GameInstance 的孤立世界调用 ExecuteConnectStringTravel 返回失败"),
            UNetTravelLibrary::ExecuteConnectStringTravel(BareWorld, TEXT("127.0.0.1:7777")).IsFailure()
        );
        BareWorld->DestroyWorld(false);
    }

    return true;
}

#endif
