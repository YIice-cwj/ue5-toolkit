/**
 * @file GameInputTestUtils.h
 * @brief GameInput 自动化测试公共 RAII 独立世界与多玩家分屏夹具声明
 */

#pragma once

#if WITH_AUTOMATION_TESTS

#include "CoreMinimal.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "System/UGameInputDeviceSubsystem.h"
#include "System/UGameInputSubsystem.h"

namespace Game::Input::Test {

/**
 * @brief 自动创建与关停独立测试 GameInstance、LocalPlayer 与 PlayerController 的 RAII 守卫
 */
class FScopedTestInputWorld {
public:
    /**
     * @brief 构造并初始化测试世界与首个本地玩家
     * @param InWorldName 测试世界名称
     * @param bSpawnPlayerController 是否同时生成首个本地玩家控制器
     */
    explicit FScopedTestInputWorld(const FName& InWorldName, bool bSpawnPlayerController = true) {
        if (GEngine == nullptr) {
            return;
        }

        GameInstance = NewObject<UGameInstance>(GEngine);
        if (GameInstance == nullptr) {
            return;
        }

        GameInstance->InitializeStandalone(InWorldName);
        CreateAdditionalLocalPlayer(0, bSpawnPlayerController);
    }

    FScopedTestInputWorld(const FScopedTestInputWorld&) = delete;
    FScopedTestInputWorld& operator=(const FScopedTestInputWorld&) = delete;
    FScopedTestInputWorld(FScopedTestInputWorld&&) = delete;
    FScopedTestInputWorld& operator=(FScopedTestInputWorld&&) = delete;

    /**
     * @brief 析构时主动关停 GameInstance
     */
    ~FScopedTestInputWorld() {
        ShutdownNow();
    }

    /**
     * @brief 幂等关停测试 GameInstance
     */
    void ShutdownNow() {
        if (GameInstance != nullptr) {
            UGameInstance* ToShutdown = GameInstance;
            GameInstance = nullptr;
            ToShutdown->Shutdown();
        }
    }

    /**
     * @brief 为分屏测试追加创建新的本地玩家（绕过无视口校验，直接绑定独立测试控制器）
     * @param ControllerId 控制器编号
     * @param bSpawnPlayerController 是否生成对应 PlayerController
     * @return 创建成功的 LocalPlayer 指针
     */
    ULocalPlayer* CreateAdditionalLocalPlayer(int32 ControllerId, bool bSpawnPlayerController = true) const {
        if (GameInstance == nullptr || GEngine == nullptr) {
            return nullptr;
        }

        ULocalPlayer* NewPlayer = NewObject<ULocalPlayer>(GEngine);
        if (NewPlayer == nullptr) {
            return nullptr;
        }

        const FPlatformUserId UserId = FPlatformUserId::CreateFromInternalId(ControllerId);

        if (GameInstance->AddLocalPlayer(NewPlayer, UserId) == INDEX_NONE) {
            return nullptr;
        }

        if (bSpawnPlayerController) {
            if (UWorld* World = GameInstance->GetWorld()) {
                if (APlayerController* PC = World->SpawnActor<APlayerController>()) {
                    PC->SetPlayer(NewPlayer);
                }
            }
        }
        return NewPlayer;
    }

    /**
     * @brief 校验测试世界、首个本地玩家与输入子系统均已就绪
     * @return 就绪返回 true
     */
    [[nodiscard]] bool IsValid() const noexcept {
        return GameInstance != nullptr
            && GameInstance->GetWorld() != nullptr
            && GetInputSubsystem(0) != nullptr
            && GetDeviceSubsystem() != nullptr;
    }

    /**
     * @brief 获取测试 GameInstance
     * @return GameInstance 指针
     */
    [[nodiscard]] UGameInstance* GetGameInstance() const noexcept {
        return GameInstance;
    }

    /**
     * @brief 获取测试 World
     * @return UWorld 指针
     */
    [[nodiscard]] UWorld* GetWorld() const noexcept {
        return GameInstance != nullptr ? GameInstance->GetWorld() : nullptr;
    }

    /**
     * @brief 获取指定下标的本地玩家
     * @param Index 本地玩家数组下标
     * @return LocalPlayer 指针
     */
    [[nodiscard]] ULocalPlayer* GetLocalPlayer(int32 Index = 0) const {
        if (GameInstance == nullptr) {
            return nullptr;
        }
        const TArray<ULocalPlayer*>& Players = GameInstance->GetLocalPlayers();
        return Players.IsValidIndex(Index) ? Players[Index] : nullptr;
    }

    /**
     * @brief 获取指定本地玩家的输入编排子系统
     * @param Index 本地玩家数组下标
     * @return UGameInputSubsystem 指针
     */
    [[nodiscard]] UGameInputSubsystem* GetInputSubsystem(int32 Index = 0) const {
        return UGameInputSubsystem::Get(GetLocalPlayer(Index));
    }

    /**
     * @brief 获取指定本地玩家的 PlayerController
     * @param Index 本地玩家数组下标
     * @return APlayerController 指针
     */
    [[nodiscard]] APlayerController* GetPlayerController(int32 Index = 0) const {
        ULocalPlayer* Player = GetLocalPlayer(Index);
        return Player != nullptr ? Player->PlayerController : nullptr;
    }

    /**
     * @brief 获取 GameInstance 级设备感知路由子系统
     * @return UGameInputDeviceSubsystem 指针
     */
    [[nodiscard]] UGameInputDeviceSubsystem* GetDeviceSubsystem() const {
        return UGameInputDeviceSubsystem::Get(GameInstance);
    }

private:
    UGameInstance* GameInstance = nullptr;
};

}  // namespace Game::Input::Test

#endif
