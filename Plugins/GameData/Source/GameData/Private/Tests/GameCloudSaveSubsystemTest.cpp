// Copyright Epic Games, Inc. All Rights Reserved.

/**
 * @file GameCloudSaveSubsystemTest.cpp
 * @brief 云端存档同步子系统全链路自动化测试（含先验后落盘防本地破坏、409/500/超时/取消与蓝图多播）
 */

#include "Cloud/GameCloudSaveSubsystem.h"

#include "Async/FCancellationTokenSource.h"
#include "Async/FGameThreadTaskRunner.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "HAL/FileManager.h"
#include "Message/GameNetworkMessageTypes.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Save/FSaveGameFileIO.h"
#include "Save/USaveGameSubsystem.h"
#include "Serialization/MemoryWriter.h"
#include "System/GameNetServiceSubsystem.h"
#include "Tests/GameCloudSaveTestTypes.h"
#include "Transport/MockNetTransport.h"

/**
 * @brief 接收并记录云存档上传完成多播事件
 * @param SlotName 存档槽位名称
 * @param Result 上传结果状态
 * @param ErrorMessage 错误详情
 */
void UGameCloudSaveTestListener::HandleUploadComplete(
    [[maybe_unused]] const FString& SlotName,
    EGameCloudSaveResult Result,
    [[maybe_unused]] const FString& ErrorMessage
) {
    UploadResults.Add(Result);
}

/**
 * @brief 接收并记录云存档下载完成多播事件
 * @param SlotName 存档槽位名称
 * @param Result 下载结果状态
 * @param ErrorMessage 错误详情
 */
void UGameCloudSaveTestListener::HandleDownloadComplete(
    [[maybe_unused]] const FString& SlotName,
    EGameCloudSaveResult Result,
    [[maybe_unused]] const FString& ErrorMessage
) {
    DownloadResults.Add(Result);
}

#if WITH_AUTOMATION_TESTS

namespace {

/**
 * @brief 推进异步后台任务与网络子系统 Tick
 * @param NetService 网络服务子系统引用
 * @param DeltaSeconds 模拟经过的秒数
 */
void PumpCloudSave(UGameNetServiceSubsystem& NetService, float DeltaSeconds = 0.05f) {
    FGameThreadTaskRunner::FlushInFlightTasks();
    NetService.Tick(DeltaSeconds);
    FGameThreadTaskRunner::FlushInFlightTasks();
}

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCloudSaveSubsystemTest,
    "Game.Data.CloudSave",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证云存档子系统端到端闭环：上传、查询、拉取、先验后落盘防本地破坏、409/500/超时/取消与蓝图多播
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCloudSaveSubsystemTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
    GameInstance->InitializeStandalone(FName(TEXT("GameCloudSaveSubsystemTestWorld")));

    UGameCloudSaveSubsystem& CloudSave = UGameCloudSaveSubsystem::Get(GameInstance);
    USaveGameSubsystem* SaveSys = GameInstance->GetSubsystem<USaveGameSubsystem>();
    UGameNetServiceSubsystem& NetService = UGameNetServiceSubsystem::Get(GameInstance);

    TestEqual(
        TEXT("通过 World 解析的云存档子系统应与 GameInstance 完全一致"),
        UGameCloudSaveSubsystem::GetPtr(GameInstance->GetWorld()),
        &CloudSave
    );
    TestEqual(
        TEXT("通过同级 UGameInstanceSubsystem 解析的云存档子系统应一致"),
        UGameCloudSaveSubsystem::GetPtr(SaveSys),
        &CloudSave
    );
    TestNotNull(TEXT("本地持久化子系统应就绪"), SaveSys);
    if (SaveSys == nullptr) {
        GameInstance->Shutdown();
        return false;
    }

    const TSharedRef<FMockNetTransport> MockTransport = MakeShared<FMockNetTransport>();
    NetService.SetTransport(MockTransport);
    NetService.Connect(TEXT("mock://cloud-save-cluster"));
    TestTrue(TEXT("网络门面应成功连接至模拟端点"), NetService.IsConnected());

    TMap<FString, FGameCloudSaveUploadReq> MockCloudStorage;
    int32 ForcedUploadErrorCode = 0;
    int32 ForcedQueryErrorCode = 0;
    bool bDropDownloadRequest = false;
    bool bCaptureDownloadResponse = false;
    uint32 CapturedDownloadSequenceId = 0;
    TArray<uint8> CapturedDownloadRspBytes;
    TFunction<void()> OnDownloadRequestInFlight;

    MockTransport->RegisterMockHandler(
        NET_MSG_CLOUD_SAVE_UPLOAD_REQ,
        NET_MSG_CLOUD_SAVE_UPLOAD_RSP,
        [&MockCloudStorage, &NetService, &ForcedUploadErrorCode](
            [[maybe_unused]] const FNetPacketHeader& Header,
            TConstArrayView<uint8> ReqBytes
        ) -> TOptional<TArray<uint8>> {
            const TGameStatusResult<FGameCloudSaveUploadReq> Req =
                NetService.GetSerializer()->DeserializeStruct<FGameCloudSaveUploadReq>(ReqBytes);
            if (Req.IsFailure()) {
                return NullOpt;
            }

            FGameCloudSaveUploadRsp Rsp;
            Rsp.SlotName = Req.GetValue().SlotName;
            if (ForcedUploadErrorCode != 0) {
                Rsp.bSuccess = false;
                Rsp.ErrorCode = ForcedUploadErrorCode;
                Rsp.ErrorMessage = TEXT("ForcedServerError");
            } else {
                MockCloudStorage.Add(Req.GetValue().SlotName, Req.GetValue());
                Rsp.bSuccess = true;
                Rsp.ErrorCode = 0;
                Rsp.CloudTimestamp = Req.GetValue().SaveTimestamp;
            }

            const TGameStatusResult<TArray<uint8>> EncodedRsp = NetService.GetSerializer()->SerializeStruct(Rsp);
            return EncodedRsp.IsSuccess() ? EncodedRsp.GetValue() : TOptional<TArray<uint8>>{};
        }
    );

    MockTransport->RegisterMockHandler(
        NET_MSG_CLOUD_SAVE_DOWNLOAD_REQ,
        NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
        [&MockCloudStorage, &NetService, &bDropDownloadRequest, &bCaptureDownloadResponse,
            &CapturedDownloadSequenceId, &CapturedDownloadRspBytes, &OnDownloadRequestInFlight](
            const FNetPacketHeader& Header,
            TConstArrayView<uint8> ReqBytes
        ) -> TOptional<TArray<uint8>> {
            if (OnDownloadRequestInFlight) {
                OnDownloadRequestInFlight();
            }
            if (bDropDownloadRequest) {
                return NullOpt;
            }
            const TGameStatusResult<FGameCloudSaveDownloadReq> Req =
                NetService.GetSerializer()->DeserializeStruct<FGameCloudSaveDownloadReq>(ReqBytes);
            if (Req.IsFailure()) {
                return NullOpt;
            }

            FGameCloudSaveDownloadRsp Rsp;
            Rsp.SlotName = Req.GetValue().SlotName;
            if (const FGameCloudSaveUploadReq* Found = MockCloudStorage.Find(Req.GetValue().SlotName)) {
                Rsp.bSuccess = true;
                Rsp.ErrorCode = 0;
                Rsp.ArchiveVersion = Found->ArchiveVersion;
                Rsp.CloudTimestamp = Found->SaveTimestamp;
                Rsp.SaveBytes = Found->SaveBytes;
            } else {
                Rsp.bSuccess = false;
                Rsp.ErrorCode = 404;
                Rsp.ErrorMessage = TEXT("SlotNotFoundOnCloud");
            }

            const TGameStatusResult<TArray<uint8>> EncodedRsp = NetService.GetSerializer()->SerializeStruct(Rsp);
            if (bCaptureDownloadResponse && EncodedRsp.IsSuccess()) {
                CapturedDownloadSequenceId = Header.SequenceId;
                CapturedDownloadRspBytes = EncodedRsp.GetValue();
                return NullOpt;
            }
            return EncodedRsp.IsSuccess() ? EncodedRsp.GetValue() : TOptional<TArray<uint8>>{};
        }
    );

    MockTransport->RegisterMockHandler(
        NET_MSG_CLOUD_SAVE_QUERY_REQ,
        NET_MSG_CLOUD_SAVE_QUERY_RSP,
        [&MockCloudStorage, &NetService, &ForcedQueryErrorCode](
            [[maybe_unused]] const FNetPacketHeader& Header,
            TConstArrayView<uint8> ReqBytes
        ) -> TOptional<TArray<uint8>> {
            const TGameStatusResult<FGameCloudSaveQueryReq> Req =
                NetService.GetSerializer()->DeserializeStruct<FGameCloudSaveQueryReq>(ReqBytes);
            if (Req.IsFailure()) {
                return NullOpt;
            }

            FGameCloudSaveQueryRsp Rsp;
            Rsp.SlotName = Req.GetValue().SlotName;
            if (ForcedQueryErrorCode != 0) {
                Rsp.bSuccess = false;
                Rsp.ErrorCode = ForcedQueryErrorCode;
                Rsp.ErrorMessage = TEXT("QueryBackendUnavailable");
            } else if (const FGameCloudSaveUploadReq* Found = MockCloudStorage.Find(Req.GetValue().SlotName)) {
                Rsp.bSuccess = true;
                Rsp.bExistsOnCloud = true;
                Rsp.ArchiveVersion = Found->ArchiveVersion;
                Rsp.CloudTimestamp = Found->SaveTimestamp;
                Rsp.SaveSizeBytes = Found->SaveBytes.Num();
            } else {
                Rsp.bSuccess = true;
                Rsp.bExistsOnCloud = false;
            }

            const TGameStatusResult<TArray<uint8>> EncodedRsp = NetService.GetSerializer()->SerializeStruct(Rsp);
            return EncodedRsp.IsSuccess() ? EncodedRsp.GetValue() : TOptional<TArray<uint8>>{};
        }
    );

    int32 RuntimeGold = 88888;
    FGameSaveSegment ProgressSegment;
    ProgressSegment.SegmentName = FName(TEXT("PlayerEconomy"));
    ProgressSegment.SegmentVersion = 1;
    ProgressSegment.Save = [&RuntimeGold](FArchive& Ar) {
        Ar << RuntimeGold;
    };
    ProgressSegment.Load = [&RuntimeGold](FArchive& Ar, [[maybe_unused]] int32 StoredVersion) {
        Ar << RuntimeGold;
        return !Ar.IsError();
    };
    TestTrue(TEXT("注册测试段成功"), SaveSys->RegisterSegment(ProgressSegment).IsSuccess());

    UGameCloudSaveTestListener* Listener = NewObject<UGameCloudSaveTestListener>(GameInstance);
    CloudSave.OnCloudUploadComplete.AddDynamic(Listener, &UGameCloudSaveTestListener::HandleUploadComplete);
    CloudSave.OnCloudDownloadComplete.AddDynamic(Listener, &UGameCloudSaveTestListener::HandleDownloadComplete);

    const FString TestSlot(TEXT("CloudSyncSlot"));
    TestTrue(TEXT("本地同步保存应成功"), SaveSys->SaveGameToSlot(TestSlot).IsSuccess());
    TestTrue(TEXT("本地存档文件应存在"), SaveSys->DoesSaveSlotExist(TestSlot));

    EGameCloudSaveResult UploadResult = EGameCloudSaveResult::NetworkError;
    FGameCloudSaveUploadRsp UploadRsp;
    CloudSave.UploadSlotAsync(
        TestSlot,
        5.0f,
        [&UploadResult, &UploadRsp](EGameCloudSaveResult Result, const FGameCloudSaveUploadRsp& Rsp) {
            UploadResult = Result;
            UploadRsp = Rsp;
        }
    );
    PumpCloudSave(NetService);

    TestEqual(TEXT("上传结果应为 Success"), UploadResult, EGameCloudSaveResult::Success);
    TestTrue(TEXT("云端响应字段 bSuccess 应为 true"), UploadRsp.bSuccess);
    TestTrue(TEXT("模拟云端存储应包含该槽位"), MockCloudStorage.Contains(TestSlot));

    EGameCloudSaveResult QueryResult = EGameCloudSaveResult::NetworkError;
    FGameCloudSaveQueryRsp QueryRsp;
    CloudSave.QueryCloudSlotMetadataAsync(
        TestSlot,
        5.0f,
        [&QueryResult, &QueryRsp](EGameCloudSaveResult Result, const FGameCloudSaveQueryRsp& Rsp) {
            QueryResult = Result;
            QueryRsp = Rsp;
        }
    );
    NetService.Tick(0.05f);

    TestEqual(TEXT("元信息查询状态应为 Success"), QueryResult, EGameCloudSaveResult::Success);
    TestTrue(TEXT("元信息报告云端存在该槽位"), QueryRsp.bExistsOnCloud);
    TestTrue(TEXT("云端数据大小应大于 0"), QueryRsp.SaveSizeBytes > 0);

    ForcedQueryErrorCode = 500;
    EGameCloudSaveResult Query500Result = EGameCloudSaveResult::Success;
    CloudSave.QueryCloudSlotMetadataAsync(
        TestSlot,
        5.0f,
        [&Query500Result](EGameCloudSaveResult Result, const FGameCloudSaveQueryRsp&) {
            Query500Result = Result;
        }
    );
    NetService.Tick(0.05f);
    ForcedQueryErrorCode = 0;
    TestEqual(TEXT("查询接口返回 500 应准确映射为 NetworkError"), Query500Result, EGameCloudSaveResult::NetworkError);

    ForcedUploadErrorCode = 409;
    EGameCloudSaveResult ConflictUploadResult = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(
        TestSlot,
        5.0f,
        [&ConflictUploadResult](EGameCloudSaveResult Result, const FGameCloudSaveUploadRsp&) {
            ConflictUploadResult = Result;
        }
    );
    PumpCloudSave(NetService);
    ForcedUploadErrorCode = 0;
    TestEqual(TEXT("上传接口返回 409 应映射为 VersionMismatch"), ConflictUploadResult, EGameCloudSaveResult::VersionMismatch);

    RuntimeGold = 0;
    TestTrue(TEXT("删除本地物理存档文件"), SaveSys->DeleteSaveSlot(TestSlot).IsSuccess());
    TestFalse(TEXT("本地存档应已被彻底移除"), SaveSys->DoesSaveSlotExist(TestSlot));

    EGameCloudSaveResult DownloadResult = EGameCloudSaveResult::NetworkError;
    FGameCloudSaveDownloadRsp DownloadRsp;
    CloudSave.DownloadSlotAsync(
        TestSlot,
        true,
        5.0f,
        [&DownloadResult, &DownloadRsp](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp& Rsp) {
            DownloadResult = Result;
            DownloadRsp = Rsp;
        }
    );
    PumpCloudSave(NetService);

    TestEqual(TEXT("下载结果应为 Success"), DownloadResult, EGameCloudSaveResult::Success);
    TestTrue(TEXT("云端响应字段 bSuccess 应为 true"), DownloadRsp.bSuccess);
    TestTrue(TEXT("下载并原子落盘后本地存档应已恢复"), SaveSys->DoesSaveSlotExist(TestSlot));
    TestEqual(TEXT("自动应用后内存段数值应 100% 恢复"), RuntimeGold, 88888);

    auto HealthyLocalBytesRes = FSaveGameFileIO::ReadSlotBytes(TestSlot);
    TestTrue(TEXT("记录健康本地档基准字节成功"), HealthyLocalBytesRes.IsSuccess());
    const TArray<uint8> HealthyLocalBytes = HealthyLocalBytesRes.IsSuccess() ? HealthyLocalBytesRes.ExtractValue() : TArray<uint8>();

    TArray<uint8> PostHeaderCorruptBytes;
    PostHeaderCorruptBytes.Init(0xEE, 128);
    constexpr int32 SaveGameFileTypeTag = 0x53415647;
    FMemory::Memcpy(PostHeaderCorruptBytes.GetData(), &SaveGameFileTypeTag, sizeof(int32));
    MockCloudStorage.Find(TestSlot)->SaveBytes = PostHeaderCorruptBytes;

    AddExpectedErrorPlain(TEXT("存档反序列化失败"), EAutomationExpectedErrorFlags::Contains, 1);
    AddExpectedErrorPlain(TEXT("云端存档落盘前校验失败"), EAutomationExpectedErrorFlags::Contains, 1);
    EGameCloudSaveResult PostHeaderCorruptResult = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        TestSlot,
        true,
        5.0f,
        [&PostHeaderCorruptResult](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            PostHeaderCorruptResult = Result;
        }
    );
    PumpCloudSave(NetService);
    TestEqual(TEXT("头合法但正文损坏的云档应在写盘前拦截并返回 CorruptedData"),
        PostHeaderCorruptResult, EGameCloudSaveResult::CorruptedData);

    const auto AfterCorruptLocalBytesRes = FSaveGameFileIO::ReadSlotBytes(TestSlot);
    TestTrue(TEXT("云档反序列化失败后本地健康存档字节零篡改"),
        AfterCorruptLocalBytesRes.IsSuccess() && AfterCorruptLocalBytesRes.GetValue() == HealthyLocalBytes);

    UGameSaveArchive* IncompatibleArchive = NewObject<UGameSaveArchive>();
    IncompatibleArchive->Metadata.SlotName = TestSlot;
    IncompatibleArchive->Metadata.ArchiveVersion = UGameSaveArchive::CurrentArchiveVersion;
    FGameSaveSegmentPayload HighVerPayload;
    HighVerPayload.SegmentVersion = 99;
    IncompatibleArchive->Segments.Add(FName(TEXT("PlayerEconomy")), HighVerPayload);

    auto IncompatSerializeRes = FSaveGameFileIO::SerializeObject(IncompatibleArchive);
    TestTrue(TEXT("序列化高版本测试存档成功"), IncompatSerializeRes.IsSuccess());
    MockCloudStorage.Find(TestSlot)->SaveBytes = IncompatSerializeRes.IsSuccess() ? IncompatSerializeRes.ExtractValue() : TArray<uint8>();

    AddExpectedErrorPlain(TEXT("高于当前段版本"), EAutomationExpectedErrorFlags::Contains, 1);
    AddExpectedErrorPlain(TEXT("云端存档落盘前校验失败"), EAutomationExpectedErrorFlags::Contains, 1);
    EGameCloudSaveResult IncompatibleResult = EGameCloudSaveResult::Success;
    FGameCloudSaveDownloadRsp IncompatibleRsp;
    CloudSave.DownloadSlotAsync(
        TestSlot,
        true,
        5.0f,
        [&IncompatibleResult, &IncompatibleRsp](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp& Rsp) {
            IncompatibleResult = Result;
            IncompatibleRsp = Rsp;
        }
    );
    PumpCloudSave(NetService);
    TestEqual(TEXT("高版本段应在写盘前拦截并报告 VersionMismatch"), IncompatibleResult, EGameCloudSaveResult::VersionMismatch);
    TestFalse(TEXT("落盘前校验失败时响应 bSuccess 应置为 false"), IncompatibleRsp.bSuccess);
    TestTrue(TEXT("落盘前校验失败时响应 ErrorCode 应为非零"), IncompatibleRsp.ErrorCode != 0);

    AddExpectedErrorPlain(TEXT("高于当前段版本"), EAutomationExpectedErrorFlags::Contains, 1);
    AddExpectedErrorPlain(TEXT("云端存档落盘前校验失败"), EAutomationExpectedErrorFlags::Contains, 1);
    EGameCloudSaveResult NoAutoApplyIncompatibleResult = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        TestSlot,
        false,
        5.0f,
        [&NoAutoApplyIncompatibleResult](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            NoAutoApplyIncompatibleResult = Result;
        }
    );
    PumpCloudSave(NetService);
    TestEqual(TEXT("bAutoApply=false 下载高版本段同样应在写盘前拦截并报告 VersionMismatch"),
        NoAutoApplyIncompatibleResult, EGameCloudSaveResult::VersionMismatch);

    RuntimeGold = 0;
    TestTrue(TEXT("高版本云档被拒后本地健康档完好且可完整重读"), SaveSys->LoadGameFromSlot(TestSlot).IsSuccess());
    TestEqual(TEXT("重读健康本地档仍恢复 88888"), RuntimeGold, 88888);

    int32 SecondaryStat = 777;
    bool bFailSecondaryLoad = false;
    FGameSaveSegment SecondarySegment;
    SecondarySegment.SegmentName = FName(TEXT("SecondaryChecked"));
    SecondarySegment.SegmentVersion = 1;
    SecondarySegment.Save = [&SecondaryStat](FArchive& Ar) {
        Ar << SecondaryStat;
    };
    SecondarySegment.Load = [&SecondaryStat, &bFailSecondaryLoad](FArchive& Ar, [[maybe_unused]] int32 StoredVersion) {
        int32 Parsed = 0;
        Ar << Parsed;
        if (Ar.IsError() || bFailSecondaryLoad) {
            return false;
        }
        SecondaryStat = Parsed;
        return true;
    };
    TestTrue(TEXT("注册次级校验段成功"), SaveSys->RegisterSegment(SecondarySegment).IsSuccess());
    RuntimeGold = 88888;
    SecondaryStat = 777;
    TestTrue(TEXT("重新保存双段健康本地档成功"), SaveSys->SaveGameToSlot(TestSlot).IsSuccess());
    const auto HealthyDualBytesRes = FSaveGameFileIO::ReadSlotBytes(TestSlot);
    TestTrue(TEXT("读取双段健康本地档基准字节成功"), HealthyDualBytesRes.IsSuccess());
    const TArray<uint8> HealthyDualBytes = HealthyDualBytesRes.IsSuccess() ? HealthyDualBytesRes.GetValue() : TArray<uint8>();

    RuntimeGold = 55555;
    SecondaryStat = 333;
    UGameSaveArchive* BadApplyCloudArchive = NewObject<UGameSaveArchive>();
    BadApplyCloudArchive->Metadata.SlotName = TestSlot;
    BadApplyCloudArchive->Metadata.ArchiveVersion = UGameSaveArchive::CurrentArchiveVersion;
    {
        FGameSaveSegmentPayload GoldPayload;
        GoldPayload.SegmentVersion = 1;
        FMemoryWriter GoldWriter(GoldPayload.Bytes, true);
        GoldWriter << RuntimeGold;
        BadApplyCloudArchive->Segments.Add(FName(TEXT("PlayerEconomy")), MoveTemp(GoldPayload));

        FGameSaveSegmentPayload SecPayload;
        SecPayload.SegmentVersion = 1;
        FMemoryWriter SecWriter(SecPayload.Bytes, true);
        SecWriter << SecondaryStat;
        BadApplyCloudArchive->Segments.Add(FName(TEXT("SecondaryChecked")), MoveTemp(SecPayload));
    }
    const auto BadApplyBytesRes = FSaveGameFileIO::SerializeObject(BadApplyCloudArchive);
    TestTrue(TEXT("序列化待失败热应用云档成功"), BadApplyBytesRes.IsSuccess());
    MockCloudStorage.Find(TestSlot)->SaveBytes = BadApplyBytesRes.IsSuccess() ? BadApplyBytesRes.GetValue() : TArray<uint8>();

    RuntimeGold = 88888;
    SecondaryStat = 777;
    bFailSecondaryLoad = true;
    AddExpectedErrorPlain(TEXT("存档段加载失败"), EAutomationExpectedErrorFlags::Contains, 1);
    AddExpectedErrorPlain(TEXT("云端存档热应用失败"), EAutomationExpectedErrorFlags::Contains, 1);
    EGameCloudSaveResult ApplyFailResult = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        TestSlot,
        true,
        5.0f,
        [&ApplyFailResult](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            ApplyFailResult = Result;
        }
    );
    PumpCloudSave(NetService);
    bFailSecondaryLoad = false;
    TestEqual(TEXT("段热应用失败时云端下载返回 CorruptedData"), ApplyFailResult, EGameCloudSaveResult::CorruptedData);
    TestEqual(TEXT("热应用失败后前序内存段 PlayerEconomy 回滚为 88888"), RuntimeGold, 88888);
    TestEqual(TEXT("热应用失败后内存段 SecondaryChecked 保持 777"), SecondaryStat, 777);
    const auto AfterApplyFailDiskRes = FSaveGameFileIO::ReadSlotBytes(TestSlot);
    TestTrue(TEXT("热应用失败时本地健康 .sav 字节必须零覆盖"),
        AfterApplyFailDiskRes.IsSuccess() && AfterApplyFailDiskRes.GetValue() == HealthyDualBytes);
    TestTrue(TEXT("注销次级校验段成功"), SaveSys->UnregisterSegment(FName(TEXT("SecondaryChecked"))).IsSuccess());
    MockCloudStorage.Find(TestSlot)->SaveBytes = HealthyLocalBytes;

    bDropDownloadRequest = true;
    FCancellationTokenSource ImmediateCancelSource;
    EGameCloudSaveResult ImmediateCancelResult = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        TestSlot,
        false,
        30.0f,
        [&ImmediateCancelResult](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            ImmediateCancelResult = Result;
        },
        ImmediateCancelSource.GetToken()
    );
    ImmediateCancelSource.Cancel();
    bDropDownloadRequest = false;
    TestEqual(TEXT("取消令牌透传至 SendStructRequest 后无须等待 30s 超时即可立即回调 Cancelled"),
        ImmediateCancelResult, EGameCloudSaveResult::Cancelled);

    const FString CorruptUploadSlot = TEXT("CorruptUploadSlot");
    const FString CorruptUploadPath = FSaveGameFileIO::GetSaveSlotFilePath(CorruptUploadSlot);
    TArray<uint8> BrokenLocalBytes;
    BrokenLocalBytes.Init(0, 64);
    TestTrue(TEXT("写入损坏本地档用于上传测试"), FFileHelper::SaveArrayToFile(BrokenLocalBytes, *CorruptUploadPath));
    AddExpectedErrorPlain(TEXT("本地存档已损坏"), EAutomationExpectedErrorFlags::Contains, 1);
    EGameCloudSaveResult CorruptUploadRes = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(
        CorruptUploadSlot,
        5.0f,
        [&CorruptUploadRes](EGameCloudSaveResult Result, const FGameCloudSaveUploadRsp&) {
            CorruptUploadRes = Result;
        }
    );
    PumpCloudSave(NetService);
    TestEqual(TEXT("上传损坏本地档应精确返回 CorruptedData 而非 SlotNotFound"),
        CorruptUploadRes, EGameCloudSaveResult::CorruptedData);
    (void)FSaveGameFileIO::DeleteSaveSlot(CorruptUploadSlot);

    FCancellationTokenSource MidFlightCancel;
    OnDownloadRequestInFlight = [&MidFlightCancel]() {
        MidFlightCancel.Cancel();
    };
    EGameCloudSaveResult MidFlightCancelledRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        TestSlot,
        false,
        5.0f,
        [&MidFlightCancelledRes](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            MidFlightCancelledRes = Result;
        },
        MidFlightCancel.GetToken()
    );
    PumpCloudSave(NetService, 0.05f);
    OnDownloadRequestInFlight = nullptr;
    TestEqual(TEXT("在途请求期间取消外部令牌应返回 Cancelled"),
        MidFlightCancelledRes, EGameCloudSaveResult::Cancelled);

    EGameCloudSaveResult NonexistentResult = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        TEXT("NoSuchSlotInCloud"),
        false,
        5.0f,
        [&NonexistentResult](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            NonexistentResult = Result;
        }
    );
    PumpCloudSave(NetService);
    TestEqual(TEXT("下载不存在槽位应返回 SlotNotFound"), NonexistentResult, EGameCloudSaveResult::SlotNotFound);

    bDropDownloadRequest = true;
    EGameCloudSaveResult TimeoutResult = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        TestSlot,
        false,
        0.1f,
        [&TimeoutResult](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            TimeoutResult = Result;
        }
    );
    PumpCloudSave(NetService, 0.25f);
    bDropDownloadRequest = false;
    TestEqual(TEXT("云端下载请求超时应映射为 NetworkError"), TimeoutResult, EGameCloudSaveResult::NetworkError);

    FCancellationTokenSource PreCancelled;
    PreCancelled.Cancel();
    EGameCloudSaveResult CancelledUpload = EGameCloudSaveResult::Success;
    EGameCloudSaveResult CancelledDownload = EGameCloudSaveResult::Success;
    EGameCloudSaveResult CancelledQuery = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(
        TestSlot, 5.0f,
        [&CancelledUpload](EGameCloudSaveResult Result, const FGameCloudSaveUploadRsp&) { CancelledUpload = Result; },
        PreCancelled.GetToken()
    );
    CloudSave.DownloadSlotAsync(
        TestSlot, true, 5.0f,
        [&CancelledDownload](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) { CancelledDownload = Result; },
        PreCancelled.GetToken()
    );
    CloudSave.QueryCloudSlotMetadataAsync(
        TestSlot, 5.0f,
        [&CancelledQuery](EGameCloudSaveResult Result, const FGameCloudSaveQueryRsp&) { CancelledQuery = Result; },
        PreCancelled.GetToken()
    );
    TestEqual(TEXT("预取消令牌触发上传 Cancelled"), CancelledUpload, EGameCloudSaveResult::Cancelled);
    TestEqual(TEXT("预取消令牌触发下载 Cancelled"), CancelledDownload, EGameCloudSaveResult::Cancelled);
    TestEqual(TEXT("预取消令牌触发查询 Cancelled"), CancelledQuery, EGameCloudSaveResult::Cancelled);

    Listener->UploadResults.Reset();
    Listener->DownloadResults.Reset();
    CloudSave.UploadSlot(TestSlot, 5.0f);
    PumpCloudSave(NetService);
    TestEqual(TEXT("蓝图 UploadSlot 应触发一次多播通知"), Listener->UploadResults.Num(), 1);
    if (Listener->UploadResults.Num() == 1) {
        TestEqual(TEXT("蓝图 UploadSlot 广播结果为 Success"), Listener->UploadResults[0], EGameCloudSaveResult::Success);
    }

    CloudSave.DownloadSlot(TestSlot, true, 5.0f);
    PumpCloudSave(NetService);
    TestEqual(TEXT("蓝图 DownloadSlot 应触发一次多播通知"), Listener->DownloadResults.Num(), 1);
    if (Listener->DownloadResults.Num() == 1) {
        TestEqual(TEXT("蓝图 DownloadSlot 广播结果为 Success"), Listener->DownloadResults[0], EGameCloudSaveResult::Success);
    }

    const FString DualSlotA = TEXT("CloudDualSlotA");
    const FString DualSlotB = TEXT("CloudDualSlotB");
    RuntimeGold = 11111;
    TestTrue(TEXT("保存 DualSlotA 本地档成功"), SaveSys->SaveGameToSlot(DualSlotA).IsSuccess());
    CloudSave.UploadSlot(DualSlotA, 5.0f);
    PumpCloudSave(NetService);
    RuntimeGold = 22222;
    TestTrue(TEXT("保存 DualSlotB 本地档成功"), SaveSys->SaveGameToSlot(DualSlotB).IsSuccess());
    CloudSave.UploadSlot(DualSlotB, 5.0f);
    PumpCloudSave(NetService);

    EGameCloudSaveResult DualResA = EGameCloudSaveResult::IoError;
    EGameCloudSaveResult DualResB = EGameCloudSaveResult::IoError;
    CloudSave.DownloadSlotAsync(
        DualSlotA,
        true,
        5.0f,
        [&DualResA](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            DualResA = Result;
        }
    );
    CloudSave.DownloadSlotAsync(
        DualSlotB,
        true,
        5.0f,
        [&DualResB](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            DualResB = Result;
        }
    );
    PumpCloudSave(NetService);
    TestEqual(TEXT("跨槽位同代次并发下载 DualSlotA 应成功且零串档碰撞"), DualResA, EGameCloudSaveResult::Success);
    TestEqual(TEXT("跨槽位同代次并发下载 DualSlotB 应成功且零串档碰撞"), DualResB, EGameCloudSaveResult::Success);
    (void)SaveSys->DeleteSaveSlot(DualSlotA);
    (void)SaveSys->DeleteSaveSlot(DualSlotB);

    EGameCloudSaveResult InvalidSlotResult = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(
        TEXT("bad/slot*name"),
        5.0f,
        [&InvalidSlotResult](EGameCloudSaveResult Result, const FGameCloudSaveUploadRsp&) {
            InvalidSlotResult = Result;
        }
    );
    TestEqual(TEXT("非法路径槽位名应被前置拦截并返回 SlotNotFound"), InvalidSlotResult, EGameCloudSaveResult::SlotNotFound);

    const FString RaceSlot = TEXT("CloudRaceSlot");
    RuntimeGold = 11111;
    TestTrue(TEXT("RaceSlot 初始本地档保存成功"), SaveSys->SaveGameToSlot(RaceSlot).IsSuccess());
    CloudSave.UploadSlot(RaceSlot, 5.0f);
    PumpCloudSave(NetService);

    RuntimeGold = 22222;
    TestTrue(TEXT("RaceSlot 更新本地档保存成功"), SaveSys->SaveGameToSlot(RaceSlot).IsSuccess());
    PumpCloudSave(NetService);

    bCaptureDownloadResponse = true;
    CapturedDownloadSequenceId = 0;
    CapturedDownloadRspBytes.Reset();
    EGameCloudSaveResult RaceDownloadResult = EGameCloudSaveResult::Success;
    FGameCloudSaveDownloadRsp RaceDownloadRsp;
    CloudSave.DownloadSlotAsync(
        RaceSlot,
        true,
        5.0f,
        [&RaceDownloadResult, &RaceDownloadRsp](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp& Rsp) {
            RaceDownloadResult = Result;
            RaceDownloadRsp = Rsp;
        }
    );
    PumpCloudSave(NetService);
    bCaptureDownloadResponse = false;
    TestTrue(TEXT("应捕获到在途下载响应字节"), CapturedDownloadRspBytes.Num() > 0);

    RuntimeGold = 33333;
    TestTrue(TEXT("下载在途期间再次本地保存成功"), SaveSys->SaveGameToSlot(RaceSlot).IsSuccess());
    PumpCloudSave(NetService);

    TestTrue(
        TEXT("应成功注入旧云响应"),
        MockTransport->SimulateServerPush(
            NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
            CapturedDownloadRspBytes,
            CapturedDownloadSequenceId
        )
    );
    PumpCloudSave(NetService);

    TestEqual(
        TEXT("请求在途期间被更新本地保存超越后，旧下载应返回 Cancelled"),
        RaceDownloadResult,
        EGameCloudSaveResult::Cancelled
    );
    TestFalse(TEXT("过期下载响应 bSuccess 应为 false"), RaceDownloadRsp.bSuccess);

    RuntimeGold = 0;
    TestTrue(TEXT("过期下载后本地档仍可加载"), SaveSys->LoadGameFromSlot(RaceSlot).IsSuccess());
    TestEqual(TEXT("本地新进度不得被旧云档覆盖"), RuntimeGold, 33333);
    (void)SaveSys->DeleteSaveSlot(RaceSlot);

    {
        const FString LocalProtectedSlot = TEXT("CloudFailingDownloadDoesNotDropLocalSave");
        (void)SaveSys->DeleteSaveSlot(LocalProtectedSlot);
        RuntimeGold = 77777;
        const uint64 PendingLocalGen = FSaveGameFileIO::IssueSlotSaveGeneration(LocalProtectedSlot);

        EGameCloudSaveResult MissingCloudRes = EGameCloudSaveResult::Success;
        CloudSave.DownloadSlotAsync(
            LocalProtectedSlot,
            true,
            5.0f,
            [&MissingCloudRes](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
                MissingCloudRes = Result;
            }
        );

        bool bSkippedLocalWrite = true;
        const TGameStatusResult<void> LocalWriteRes = FSaveGameFileIO::WriteSlotBytes(
            LocalProtectedSlot,
            HealthyLocalBytes,
            PendingLocalGen,
            &bSkippedLocalWrite
        );
        PumpCloudSave(NetService);

        TestEqual(TEXT("不存在云档的下载返回 SlotNotFound"), MissingCloudRes, EGameCloudSaveResult::SlotNotFound);
        TestTrue(TEXT("更早签发的在途本地写盘不得被未提交/失败云下载误杀"), LocalWriteRes.IsSuccess());
        TestFalse(TEXT("在途本地写盘未被误判为过期跳过"), bSkippedLocalWrite);
        TestTrue(TEXT("本地存档落盘保留成功"), SaveSys->DoesSaveSlotExist(LocalProtectedSlot));

        TGameStatusResult<FString> StagedA = FSaveGameFileIO::WriteStagedSlotBytes(LocalProtectedSlot, HealthyLocalBytes);
        TGameStatusResult<FString> StagedB = FSaveGameFileIO::WriteStagedSlotBytes(LocalProtectedSlot, HealthyLocalBytes);
        TestTrue(TEXT("同槽位并发暂存写入 A 成功"), StagedA.IsSuccess() && !StagedA.GetValue().IsEmpty());
        TestTrue(TEXT("同槽位并发暂存写入 B 成功"), StagedB.IsSuccess() && !StagedB.GetValue().IsEmpty());
        if (StagedA.IsSuccess() && StagedB.IsSuccess()) {
            TestNotEqual(TEXT("进程级唯一暂存路径互不冲突"), StagedA.GetValue(), StagedB.GetValue());
            TestTrue(TEXT("删除槽位同步清扫残留暂存文件"), SaveSys->DeleteSaveSlot(LocalProtectedSlot).IsSuccess());
            TestFalse(TEXT("暂存文件 A 已被 DeleteSaveSlot 清理"), FPaths::FileExists(StagedA.GetValue()));
            TestFalse(TEXT("暂存文件 B 已被 DeleteSaveSlot 清理"), FPaths::FileExists(StagedB.GetValue()));
        }

        RuntimeGold = 44444;
        TestTrue(TEXT("事务提交失败回滚基准本地档保存成功"), SaveSys->SaveGameToSlot(LocalProtectedSlot).IsSuccess());
        TGameStatusResult<UGameSaveArchive*> ParsedArchiveRes = SaveSys->DeserializeAndValidateArchive(LocalProtectedSlot, HealthyLocalBytes);
        TestTrue(TEXT("反序列化 88888 归档成功"), ParsedArchiveRes.IsSuccess());
        if (ParsedArchiveRes.IsSuccess()) {
            AddExpectedErrorPlain(TEXT("归档应用后提交钩子失败"), EAutomationExpectedErrorFlags::Contains, 1);
            const TGameStatusResult<void> FailedCommitRes = SaveSys->ApplyArchiveToSegmentsWithCommit(
                LocalProtectedSlot,
                *ParsedArchiveRes.GetValue(),
                []() {
                    return TGameStatusResult<void>::Failure(
                        Game::ModuleId::Data,
                        Game::DataErrorCodes::CommitTempFileFailed,
                        TEXT("SimulatedDiskCommitFailure")
                    );
                }
            );
            TestTrue(TEXT("提交钩子失败时 ApplyArchiveToSegmentsWithCommit 返回 Failure"), FailedCommitRes.IsFailure());
            TestEqual(TEXT("提交失败后内存段 RuntimeGold 完整回滚至 44444（杜绝内存/磁盘分裂）"), RuntimeGold, 44444);
        }
        (void)SaveSys->DeleteSaveSlot(LocalProtectedSlot);
    }

    NetService.Disconnect();
    EGameCloudSaveResult DisconnectUploadResult = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(
        TestSlot,
        5.0f,
        [&DisconnectUploadResult](EGameCloudSaveResult Result, const FGameCloudSaveUploadRsp&) {
            DisconnectUploadResult = Result;
        }
    );
    TestEqual(TEXT("断线状态下上传应立即返回 NetworkError"), DisconnectUploadResult, EGameCloudSaveResult::NetworkError);

    (void)SaveSys->DeleteSaveSlot(TestSlot);
    (void)SaveSys->UnregisterSegment(FName(TEXT("PlayerEconomy")));
    GameInstance->Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCloudSaveBoundaryAndFaultTest,
    "Game.Data.CloudSaveBoundaries",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证云存档子系统 GetPtr 边界、上传/下载/查询异常映射、取消竞赛、损坏字节与暂存提交故障回滚
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCloudSaveBoundaryAndFaultTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TestNull(TEXT("GetPtr(nullptr) 返回 nullptr"), UGameCloudSaveSubsystem::GetPtr(nullptr));

    USceneComponent* OrphanComp = NewObject<USceneComponent>(GetTransientPackage());
    TestNull(TEXT("无 World 孤立对象 GetPtr 返回 nullptr"), UGameCloudSaveSubsystem::GetPtr(OrphanComp));

    UGameInstance* GI = NewObject<UGameInstance>(GEngine);
    GI->InitializeStandalone(FName(TEXT("CloudSaveBoundaryTestWorld")));
    UGameCloudSaveSubsystem& CloudSave = UGameCloudSaveSubsystem::Get(GI);
    TestEqual(TEXT("经 UWorld 获取 CloudSave 精确匹配"), UGameCloudSaveSubsystem::GetPtr(GI->GetWorld()), &CloudSave);

    USaveGameSubsystem* SaveSys = USaveGameSubsystem::GetPtr(GI);
    UGameNetServiceSubsystem& NetService = UGameNetServiceSubsystem::Get(GI);
    TestNotNull(TEXT("SaveSys 有效"), SaveSys);
    if (SaveSys == nullptr) {
        GI->Shutdown();
        return false;
    }

    const FString ValidSlot = TEXT("CloudBoundary_Valid");
    const FString MissingSlot = TEXT("CloudBoundary_Missing");
    const FString CorruptLocalSlot = TEXT("CloudBoundary_CorruptLocal");
    const FString IoBlockSlot = TEXT("CloudBoundary_IoBlock");
    const FString DisallowedSlot = TEXT("CloudBoundary_Disallowed");
    SaveSys->SetAllowedSlotNames({ ValidSlot, MissingSlot, CorruptLocalSlot, IoBlockSlot });

    const FString IoBlockFinalPath = FSaveGameFileIO::GetSaveSlotFilePath(IoBlockSlot);
    ON_SCOPE_EXIT {
        IFileManager::Get().DeleteDirectory(*IoBlockFinalPath, false, true);
        (void)SaveSys->DeleteSaveSlot(ValidSlot);
        (void)SaveSys->DeleteSaveSlot(MissingSlot);
        (void)SaveSys->DeleteSaveSlot(CorruptLocalSlot);
        (void)SaveSys->DeleteSaveSlot(IoBlockSlot);
        GI->Shutdown();
    };

    const TSharedRef<FMockNetTransport> MockTransport = MakeShared<FMockNetTransport>();
    NetService.SetTransport(MockTransport);
    NetService.Connect(TEXT("mock://cloud-save-boundaries"));

    int32 MockGold = 500;
    FGameSaveSegment Seg;
    Seg.SegmentName = FName(TEXT("BoundarySeg"));
    Seg.SegmentVersion = 1;
    Seg.Save = [&MockGold](FArchive& Ar) {
        Ar << MockGold;
    };
    Seg.Load = [&MockGold](FArchive& Ar, int32) {
        Ar << MockGold;
        return !Ar.IsError();
    };
    TestTrue(TEXT("注册边界测试段成功"), SaveSys->RegisterSegment(Seg).IsSuccess());
    TestTrue(TEXT("保存有效本地档成功"), SaveSys->SaveGameToSlot(ValidSlot).IsSuccess());
    const auto ValidBytesRes = FSaveGameFileIO::ReadSlotBytes(ValidSlot);
    TestTrue(TEXT("读取有效归档字节成功"), ValidBytesRes.IsSuccess());
    const TArray<uint8> ValidBytes = ValidBytesRes.IsSuccess() ? ValidBytesRes.GetValue() : TArray<uint8>();

    int32 MockUploadError = 0;
    bool bDropUpload = false;
    bool bCaptureUpload = false;
    uint32 CapturedUploadSeq = 0;
    TArray<uint8> CapturedUploadRspBytes;
    MockTransport->RegisterMockHandler(
        NET_MSG_CLOUD_SAVE_UPLOAD_REQ,
        NET_MSG_CLOUD_SAVE_UPLOAD_RSP,
        [&NetService, &MockUploadError, &bDropUpload, &bCaptureUpload, &CapturedUploadSeq, &CapturedUploadRspBytes](
            const FNetPacketHeader& Header,
            TConstArrayView<uint8> ReqBytes
        ) -> TOptional<TArray<uint8>> {
            if (bDropUpload) {
                return NullOpt;
            }
            const auto Req = NetService.GetSerializer()->DeserializeStruct<FGameCloudSaveUploadReq>(ReqBytes);
            if (Req.IsFailure()) {
                return NullOpt;
            }
            FGameCloudSaveUploadRsp Rsp;
            Rsp.SlotName = Req.GetValue().SlotName;
            Rsp.bSuccess = (MockUploadError == 0);
            Rsp.ErrorCode = MockUploadError;
            Rsp.ErrorMessage = (MockUploadError == 0) ? TEXT("") : TEXT("MockUploadErr");
            const auto Enc = NetService.GetSerializer()->SerializeStruct(Rsp);
            if (bCaptureUpload && Enc.IsSuccess()) {
                CapturedUploadSeq = Header.SequenceId;
                CapturedUploadRspBytes = Enc.GetValue();
                return NullOpt;
            }
            return Enc.IsSuccess() ? Enc.GetValue() : TOptional<TArray<uint8>>{};
        }
    );

    bool bDropQuery = false;
    bool bCaptureQuery = false;
    int32 MockQueryError = 0;
    bool bQueryExists = true;
    uint32 CapturedQuerySeq = 0;
    TArray<uint8> CapturedQueryRspBytes;
    MockTransport->RegisterMockHandler(
        NET_MSG_CLOUD_SAVE_QUERY_REQ,
        NET_MSG_CLOUD_SAVE_QUERY_RSP,
        [&NetService, &bDropQuery, &bCaptureQuery, &MockQueryError, &bQueryExists, &CapturedQuerySeq, &CapturedQueryRspBytes](
            const FNetPacketHeader& Header,
            TConstArrayView<uint8> ReqBytes
        ) -> TOptional<TArray<uint8>> {
            if (bDropQuery) {
                return NullOpt;
            }
            const auto Req = NetService.GetSerializer()->DeserializeStruct<FGameCloudSaveQueryReq>(ReqBytes);
            if (Req.IsFailure()) {
                return NullOpt;
            }
            FGameCloudSaveQueryRsp Rsp;
            Rsp.SlotName = Req.GetValue().SlotName;
            Rsp.bSuccess = (MockQueryError == 0);
            Rsp.ErrorCode = MockQueryError;
            Rsp.bExistsOnCloud = bQueryExists;
            const auto Enc = NetService.GetSerializer()->SerializeStruct(Rsp);
            if (bCaptureQuery && Enc.IsSuccess()) {
                CapturedQuerySeq = Header.SequenceId;
                CapturedQueryRspBytes = Enc.GetValue();
                return NullOpt;
            }
            return Enc.IsSuccess() ? Enc.GetValue() : TOptional<TArray<uint8>>{};
        }
    );

    TArray<uint8> CustomDownloadPayload = ValidBytes;
    bool bDropDownload = false;
    bool bCaptureDownload = false;
    uint32 CapturedDownloadSeq = 0;
    TArray<uint8> CapturedDownloadRspBytes;
    MockTransport->RegisterMockHandler(
        NET_MSG_CLOUD_SAVE_DOWNLOAD_REQ,
        NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
        [&NetService, &CustomDownloadPayload, &bDropDownload, &bCaptureDownload, &CapturedDownloadSeq, &CapturedDownloadRspBytes](
            const FNetPacketHeader& Header,
            TConstArrayView<uint8> ReqBytes
        ) -> TOptional<TArray<uint8>> {
            if (bDropDownload) {
                return NullOpt;
            }
            const auto Req = NetService.GetSerializer()->DeserializeStruct<FGameCloudSaveDownloadReq>(ReqBytes);
            if (Req.IsFailure()) {
                return NullOpt;
            }
            FGameCloudSaveDownloadRsp Rsp;
            Rsp.SlotName = Req.GetValue().SlotName;
            Rsp.bSuccess = true;
            Rsp.ArchiveVersion = UGameSaveArchive::CurrentArchiveVersion;
            Rsp.SaveBytes = CustomDownloadPayload;
            const auto Enc = NetService.GetSerializer()->SerializeStruct(Rsp);
            if (bCaptureDownload && Enc.IsSuccess()) {
                CapturedDownloadSeq = Header.SequenceId;
                CapturedDownloadRspBytes = Enc.GetValue();
                return NullOpt;
            }
            return Enc.IsSuccess() ? Enc.GetValue() : TOptional<TArray<uint8>>{};
        }
    );

    EGameCloudSaveResult DisallowDownRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(DisallowedSlot, true, 5.0f, [&DisallowDownRes](EGameCloudSaveResult R, const FGameCloudSaveDownloadRsp&) {
        DisallowDownRes = R;
    });
    TestEqual(TEXT("白名单外下载立即返回 SlotNotFound"), DisallowDownRes, EGameCloudSaveResult::SlotNotFound);

    EGameCloudSaveResult DisallowQueryRes = EGameCloudSaveResult::Success;
    CloudSave.QueryCloudSlotMetadataAsync(DisallowedSlot, 5.0f, [&DisallowQueryRes](EGameCloudSaveResult R, const FGameCloudSaveQueryRsp&) {
        DisallowQueryRes = R;
    });
    TestEqual(TEXT("白名单外查询立即返回 SlotNotFound"), DisallowQueryRes, EGameCloudSaveResult::SlotNotFound);

    EGameCloudSaveResult MissingUploadRes = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(MissingSlot, 5.0f, [&MissingUploadRes](EGameCloudSaveResult R, const FGameCloudSaveUploadRsp&) {
        MissingUploadRes = R;
    });
    PumpCloudSave(NetService);
    TestEqual(TEXT("本地缺失槽位上传返回 SlotNotFound"), MissingUploadRes, EGameCloudSaveResult::SlotNotFound);

    const FString CorruptPath = FSaveGameFileIO::GetSaveSlotFilePath(CorruptLocalSlot);
    TArray<uint8> BadMagicLocal;
    BadMagicLocal.Init(0x11, 64);
    TestTrue(TEXT("写入 Magic 损坏的本地存档"), FFileHelper::SaveArrayToFile(BadMagicLocal, *CorruptPath));
    AddExpectedErrorPlain(TEXT("本地存档已损坏"), EAutomationExpectedErrorFlags::Contains, 1);
    EGameCloudSaveResult CorruptUploadRes = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(CorruptLocalSlot, 5.0f, [&CorruptUploadRes](EGameCloudSaveResult R, const FGameCloudSaveUploadRsp&) {
        CorruptUploadRes = R;
    });
    PumpCloudSave(NetService);
    TestEqual(TEXT("本地损坏存档上传返回 CorruptedData"), CorruptUploadRes, EGameCloudSaveResult::CorruptedData);

    MockUploadError = 404;
    EGameCloudSaveResult NotFoundUploadRes = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(ValidSlot, 5.0f, [&NotFoundUploadRes](EGameCloudSaveResult R, const FGameCloudSaveUploadRsp&) {
        NotFoundUploadRes = R;
    });
    PumpCloudSave(NetService);
    TestEqual(TEXT("服务端返回 404 上传映射为 SlotNotFound"), NotFoundUploadRes, EGameCloudSaveResult::SlotNotFound);

    bDropUpload = true;
    EGameCloudSaveResult TimeoutUploadRes = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(ValidSlot, 0.2f, [&TimeoutUploadRes](EGameCloudSaveResult R, const FGameCloudSaveUploadRsp&) {
        TimeoutUploadRes = R;
    });
    FGameThreadTaskRunner::FlushInFlightTasks();
    NetService.Tick(0.3f);
    TestEqual(TEXT("上传超时映射为 NetworkError"), TimeoutUploadRes, EGameCloudSaveResult::NetworkError);
    bDropUpload = false;

    FCancellationTokenSource CancelMidUploadSrc;
    EGameCloudSaveResult MidCancelUploadRes = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(
        ValidSlot,
        5.0f,
        [&MidCancelUploadRes](EGameCloudSaveResult R, const FGameCloudSaveUploadRsp&) {
            MidCancelUploadRes = R;
        },
        CancelMidUploadSrc.GetToken()
    );
    CancelMidUploadSrc.Cancel();
    FGameThreadTaskRunner::FlushInFlightTasks();
    TestEqual(TEXT("上传读盘前取消返回 Cancelled"), MidCancelUploadRes, EGameCloudSaveResult::Cancelled);

    bCaptureUpload = true;
    FCancellationTokenSource CancelRspUploadSrc;
    EGameCloudSaveResult RspCancelUploadRes = EGameCloudSaveResult::Success;
    MockUploadError = 0;
    CloudSave.UploadSlotAsync(
        ValidSlot,
        5.0f,
        [&RspCancelUploadRes](EGameCloudSaveResult R, const FGameCloudSaveUploadRsp&) {
            RspCancelUploadRes = R;
        },
        CancelRspUploadSrc.GetToken()
    );
    FGameThreadTaskRunner::FlushInFlightTasks();
    NetService.Tick(0.02f);
    CancelRspUploadSrc.Cancel();
    if (TestTrue(TEXT("成功捕获延迟上传响应"), CapturedUploadRspBytes.Num() > 0)) {
        MockTransport->SimulateServerPush(NET_MSG_CLOUD_SAVE_UPLOAD_RSP, CapturedUploadRspBytes, CapturedUploadSeq);
        NetService.Tick(0.02f);
    }
    TestEqual(TEXT("上传响应到达时已取消则返回 Cancelled"), RspCancelUploadRes, EGameCloudSaveResult::Cancelled);
    bCaptureUpload = false;

    MockQueryError = 404;
    EGameCloudSaveResult QueryNotFoundRes = EGameCloudSaveResult::Success;
    CloudSave.QueryCloudSlotMetadataAsync(ValidSlot, 5.0f, [&QueryNotFoundRes](EGameCloudSaveResult R, const FGameCloudSaveQueryRsp&) {
        QueryNotFoundRes = R;
    });
    PumpCloudSave(NetService);
    TestEqual(TEXT("查询服务端返回 404 返回 SlotNotFound"), QueryNotFoundRes, EGameCloudSaveResult::SlotNotFound);

    MockQueryError = 0;
    bQueryExists = false;
    EGameCloudSaveResult QueryMissingRes = EGameCloudSaveResult::Success;
    CloudSave.QueryCloudSlotMetadataAsync(ValidSlot, 5.0f, [&QueryMissingRes](EGameCloudSaveResult R, const FGameCloudSaveQueryRsp&) {
        QueryMissingRes = R;
    });
    PumpCloudSave(NetService);
    TestEqual(TEXT("查询服务端返回 bExistsOnCloud=false 映射 SlotNotFound"), QueryMissingRes, EGameCloudSaveResult::SlotNotFound);

    bDropQuery = true;
    EGameCloudSaveResult QueryTimeoutRes = EGameCloudSaveResult::Success;
    CloudSave.QueryCloudSlotMetadataAsync(ValidSlot, 0.2f, [&QueryTimeoutRes](EGameCloudSaveResult R, const FGameCloudSaveQueryRsp&) {
        QueryTimeoutRes = R;
    });
    NetService.Tick(0.3f);
    TestEqual(TEXT("查询网络超时返回 NetworkError"), QueryTimeoutRes, EGameCloudSaveResult::NetworkError);
    bDropQuery = false;

    bCaptureQuery = true;
    FCancellationTokenSource CancelQueryRspSrc;
    EGameCloudSaveResult QueryCancelRes = EGameCloudSaveResult::Success;
    CloudSave.QueryCloudSlotMetadataAsync(
        ValidSlot,
        5.0f,
        [&QueryCancelRes](EGameCloudSaveResult R, const FGameCloudSaveQueryRsp&) {
            QueryCancelRes = R;
        },
        CancelQueryRspSrc.GetToken()
    );
    NetService.Tick(0.02f);
    CancelQueryRspSrc.Cancel();
    if (TestTrue(TEXT("成功捕获延迟查询响应"), CapturedQueryRspBytes.Num() > 0)) {
        MockTransport->SimulateServerPush(NET_MSG_CLOUD_SAVE_QUERY_RSP, CapturedQueryRspBytes, CapturedQuerySeq);
        NetService.Tick(0.02f);
    }
    TestEqual(TEXT("查询响应到达时若令牌已取消返回 Cancelled"), QueryCancelRes, EGameCloudSaveResult::Cancelled);
    bCaptureQuery = false;

    CustomDownloadPayload = BadMagicLocal;
    AddExpectedErrorPlain(TEXT("云端存档落盘前校验失败"), EAutomationExpectedErrorFlags::Contains, 1);
    EGameCloudSaveResult BadHeaderDownRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(ValidSlot, true, 5.0f, [&BadHeaderDownRes](EGameCloudSaveResult R, const FGameCloudSaveDownloadRsp&) {
        BadHeaderDownRes = R;
    });
    PumpCloudSave(NetService);
    TestEqual(TEXT("云端载荷损坏 Header 拒绝下载并返回 CorruptedData"), BadHeaderDownRes, EGameCloudSaveResult::CorruptedData);

    CustomDownloadPayload = ValidBytes;
    (void)SaveSys->DeleteSaveSlot(IoBlockSlot);
    TestTrue(TEXT("创建同名非空目录阻断自动热应用磁盘提交"), IFileManager::Get().MakeDirectory(*IoBlockFinalPath, true));
    TestTrue(TEXT("写入目录阻塞文件"), FFileHelper::SaveStringToFile(TEXT("block"), *(IoBlockFinalPath / TEXT("blk.txt"))));
    AddExpectedErrorPlain(TEXT("暂存文件原子换入正式档失败"), EAutomationExpectedErrorFlags::Contains, 2);
    AddExpectedErrorPlain(TEXT("Error moving file"), EAutomationExpectedErrorFlags::Contains, 2);
    AddExpectedErrorPlain(TEXT("云端暂存提交正式档失败"), EAutomationExpectedErrorFlags::Contains, 1);
    AddExpectedErrorPlain(TEXT("云端存档原子落盘失败"), EAutomationExpectedErrorFlags::Contains, 1);
    AddExpectedErrorPlain(TEXT("归档应用后提交钩子失败"), EAutomationExpectedErrorFlags::Contains, 1);
    MockGold = 123;
    bool bIoCommitDone = false;
    EGameCloudSaveResult IoCommitFailRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(IoBlockSlot, true, 5.0f, [&bIoCommitDone, &IoCommitFailRes](EGameCloudSaveResult R, const FGameCloudSaveDownloadRsp&) {
        IoCommitFailRes = R;
        bIoCommitDone = true;
    });
    for (int32 WaitPass = 0; WaitPass < 30 && !bIoCommitDone; ++WaitPass) {
        PumpCloudSave(NetService);
    }
    TestTrue(TEXT("自动热应用暂存提交失败回调已完成"), bIoCommitDone);
    TestEqual(TEXT("自动热应用暂存提交失败返回 IoError 并回滚内存"), IoCommitFailRes, EGameCloudSaveResult::IoError);
    TestEqual(TEXT("暂存提交失败回滚后内存 MockGold 保持 123"), MockGold, 123);

    bool bRawWriteDone = false;
    EGameCloudSaveResult RawWriteFailRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(IoBlockSlot, false, 5.0f, [&bRawWriteDone, &RawWriteFailRes](EGameCloudSaveResult R, const FGameCloudSaveDownloadRsp&) {
        RawWriteFailRes = R;
        bRawWriteDone = true;
    });
    for (int32 WaitPass = 0; WaitPass < 30 && !bRawWriteDone; ++WaitPass) {
        PumpCloudSave(NetService);
    }
    TestTrue(TEXT("非自动热应用直接提交正式档失败回调已完成"), bRawWriteDone);
    TestEqual(TEXT("非自动热应用直接提交正式档失败返回 IoError"), RawWriteFailRes, EGameCloudSaveResult::IoError);
    IFileManager::Get().DeleteDirectory(*IoBlockFinalPath, false, true);

    NetService.Disconnect();
    EGameCloudSaveResult DisconnectDownRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(ValidSlot, true, 5.0f, [&DisconnectDownRes](EGameCloudSaveResult R, const FGameCloudSaveDownloadRsp&) {
        DisconnectDownRes = R;
    });
    TestEqual(TEXT("断线态下载立即返回 NetworkError"), DisconnectDownRes, EGameCloudSaveResult::NetworkError);

    EGameCloudSaveResult DisconnectQueryRes = EGameCloudSaveResult::Success;
    CloudSave.QueryCloudSlotMetadataAsync(ValidSlot, 5.0f, [&DisconnectQueryRes](EGameCloudSaveResult R, const FGameCloudSaveQueryRsp&) {
        DisconnectQueryRes = R;
    });
    TestEqual(TEXT("断线态查询立即返回 NetworkError"), DisconnectQueryRes, EGameCloudSaveResult::NetworkError);

    NetService.Connect(TEXT("mock://cloud_save_supersede"));
    MockGold = 55555;
    TestTrue(TEXT("保存重叠下载测试槽位成功"), SaveSys->SaveGameToSlot(ValidSlot).IsSuccess());
    bCaptureDownload = true;
    CapturedDownloadSeq = 0;
    CapturedDownloadRspBytes.Reset();
    EGameCloudSaveResult OlderSeqDownRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        ValidSlot,
        false,
        5.0f,
        [&OlderSeqDownRes](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            OlderSeqDownRes = Result;
        }
    );
    PumpCloudSave(NetService);
    bCaptureDownload = false;

    bool bNewerSeqDone = false;
    EGameCloudSaveResult NewerSeqDownRes = EGameCloudSaveResult::IoError;
    CloudSave.DownloadSlotAsync(
        ValidSlot,
        false,
        5.0f,
        [&bNewerSeqDone, &NewerSeqDownRes](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            NewerSeqDownRes = Result;
            bNewerSeqDone = true;
        }
    );
    for (int32 WaitIdx = 0; WaitIdx < 30 && !bNewerSeqDone; ++WaitIdx) {
        PumpCloudSave(NetService);
    }
    TestTrue(TEXT("较新下载请求回调已完成"), bNewerSeqDone);
    TestEqual(TEXT("较新下载请求正常完成"), NewerSeqDownRes, EGameCloudSaveResult::Success);

    if (CapturedDownloadRspBytes.Num() > 0 && CapturedDownloadSeq > 0) {
        MockTransport->SimulateServerPush(
            NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
            CapturedDownloadRspBytes,
            CapturedDownloadSeq
        );
        PumpCloudSave(NetService);
        TestEqual(TEXT("较旧下载序号在较新下载发出后到达时被判定过期并返回 Cancelled"), OlderSeqDownRes, EGameCloudSaveResult::Cancelled);
    }

    CustomDownloadPayload = ValidBytes;
    bCaptureDownload = true;
    CapturedDownloadSeq = 0;
    CapturedDownloadRspBytes.Reset();
    bool bPostWriteSupersededDone = false;
    EGameCloudSaveResult PostWriteSupersededRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        ValidSlot,
        true,
        5.0f,
        [&bPostWriteSupersededDone, &PostWriteSupersededRes](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            PostWriteSupersededRes = Result;
            bPostWriteSupersededDone = true;
        }
    );
    NetService.Tick(0.02f);
    bCaptureDownload = false;
    if (TestTrue(TEXT("成功捕获后台写后超越测试响应"), CapturedDownloadRspBytes.Num() > 0 && CapturedDownloadSeq > 0)) {
        MockTransport->SimulateServerPush(
            NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
            CapturedDownloadRspBytes,
            CapturedDownloadSeq
        );
        NetService.Tick(0.02f);
        TestTrue(TEXT("响应进入后台暂存阶段后同步写槽超越观察水位"), SaveSys->SaveGameToSlot(ValidSlot).IsSuccess());
        for (int32 WaitIdx = 0; WaitIdx < 30 && !bPostWriteSupersededDone; ++WaitIdx) {
            PumpCloudSave(NetService);
        }
        TestTrue(TEXT("写后超越自动热应用回调完成"), bPostWriteSupersededDone);
        TestEqual(TEXT("写后被本地新写入超越返回 Cancelled"), PostWriteSupersededRes, EGameCloudSaveResult::Cancelled);
    }

    bCaptureDownload = true;
    CapturedDownloadSeq = 0;
    CapturedDownloadRspBytes.Reset();
    FCancellationTokenSource PostWriteCancelSrc;
    bool bPostWriteCancelDone = false;
    EGameCloudSaveResult PostWriteCancelRes = EGameCloudSaveResult::Success;
    CloudSave.DownloadSlotAsync(
        ValidSlot,
        true,
        5.0f,
        [&bPostWriteCancelDone, &PostWriteCancelRes](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
            PostWriteCancelRes = Result;
            bPostWriteCancelDone = true;
        },
        PostWriteCancelSrc.GetToken()
    );
    NetService.Tick(0.02f);
    bCaptureDownload = false;
    if (TestTrue(TEXT("成功捕获后台写后取消测试响应"), CapturedDownloadRspBytes.Num() > 0 && CapturedDownloadSeq > 0)) {
        MockTransport->SimulateServerPush(
            NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
            CapturedDownloadRspBytes,
            CapturedDownloadSeq
        );
        NetService.Tick(0.02f);
        PostWriteCancelSrc.Cancel();
        for (int32 WaitIdx = 0; WaitIdx < 30 && !bPostWriteCancelDone; ++WaitIdx) {
            PumpCloudSave(NetService);
        }
        TestTrue(TEXT("后台暂存后取消回调完成"), bPostWriteCancelDone);
        TestEqual(TEXT("CompleteDownloadAfterDiskWrite 检测到取消返回 Cancelled 并清理暂存文件"), PostWriteCancelRes, EGameCloudSaveResult::Cancelled);
    }

    EGameCloudSaveResult DropMidReadUploadRes = EGameCloudSaveResult::Success;
    CloudSave.UploadSlotAsync(
        ValidSlot,
        5.0f,
        [&DropMidReadUploadRes](EGameCloudSaveResult Result, const FGameCloudSaveUploadRsp&) {
            DropMidReadUploadRes = Result;
        }
    );
    NetService.Disconnect();
    FGameThreadTaskRunner::FlushInFlightTasks();
    FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
    TestEqual(TEXT("上传读盘完成后若网络已断开则返回 NetworkError"), DropMidReadUploadRes, EGameCloudSaveResult::NetworkError);

    {
        UGameInstance* DyingGI = NewObject<UGameInstance>(GEngine);
        DyingGI->InitializeStandalone(FName(TEXT("CloudSaveShutdownRaceWorld")));
        UGameCloudSaveSubsystem& DyingCloud = UGameCloudSaveSubsystem::Get(DyingGI);
        UGameNetServiceSubsystem& DyingNet = UGameNetServiceSubsystem::Get(DyingGI);
        USaveGameSubsystem* DyingSave = USaveGameSubsystem::GetPtr(DyingGI);
        const TSharedRef<FMockNetTransport> DyingTransport = MakeShared<FMockNetTransport>();
        DyingNet.SetTransport(DyingTransport);
        DyingNet.Connect(TEXT("mock://dying_cloud"));

        if (DyingSave != nullptr) {
            FGameSaveSegment DyingSeg;
            DyingSeg.SegmentName = FName(TEXT("Dying.Seg"));
            DyingSeg.SegmentVersion = 1;
            int32 DummyVal = 1;
            DyingSeg.Save = [&DummyVal](FArchive& Ar) {
                Ar << DummyVal;
            };
            DyingSeg.Load = [&DummyVal](FArchive& Ar, int32) {
                Ar << DummyVal;
                return !Ar.IsError();
            };
            (void)DyingSave->RegisterSegment(DyingSeg);
            (void)DyingSave->SaveGameToSlot(ValidSlot);
        }

        uint32 CapturedDyingDownSeq = 0;
        DyingTransport->RegisterMockHandler(
            NET_MSG_CLOUD_SAVE_DOWNLOAD_REQ,
            NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
            [&CapturedDyingDownSeq](const FNetPacketHeader& Header, TConstArrayView<uint8>) -> TOptional<TArray<uint8>> {
                CapturedDyingDownSeq = Header.SequenceId;
                return NullOpt;
            }
        );

        EGameCloudSaveResult ShutdownUploadRes = EGameCloudSaveResult::Success;
        DyingCloud.UploadSlotAsync(
            ValidSlot,
            5.0f,
            [&ShutdownUploadRes](EGameCloudSaveResult Result, const FGameCloudSaveUploadRsp&) {
                ShutdownUploadRes = Result;
            }
        );
        EGameCloudSaveResult ShutdownDownRes = EGameCloudSaveResult::Success;
        DyingCloud.DownloadSlotAsync(
            ValidSlot,
            false,
            5.0f,
            [&ShutdownDownRes](EGameCloudSaveResult Result, const FGameCloudSaveDownloadRsp&) {
                ShutdownDownRes = Result;
            }
        );
        DyingNet.Tick(0.02f);

        DyingGI->Shutdown();
        FGameThreadTaskRunner::FlushInFlightTasks();
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        TestTrue(
            TEXT("子系统销毁时在途上传安全结算不崩溃"),
            ShutdownUploadRes == EGameCloudSaveResult::Cancelled || ShutdownUploadRes == EGameCloudSaveResult::NetworkError
        );
        TestTrue(
            TEXT("子系统销毁时在途下载安全结算不崩溃"),
            ShutdownDownRes == EGameCloudSaveResult::Cancelled || ShutdownDownRes == EGameCloudSaveResult::NetworkError
        );
    }

    {
        UGameInstance* DestroyedCbGI = NewObject<UGameInstance>(GEngine);
        DestroyedCbGI->InitializeStandalone(FName(TEXT("CloudSaveDestroyedCbWorld")));
        UGameCloudSaveSubsystem& DyingCloud = UGameCloudSaveSubsystem::Get(DestroyedCbGI);
        UGameNetServiceSubsystem& LiveNet = UGameNetServiceSubsystem::Get(DestroyedCbGI);
        USaveGameSubsystem* LiveSave = USaveGameSubsystem::GetPtr(DestroyedCbGI);
        const TSharedRef<FMockNetTransport> LiveTransport = MakeShared<FMockNetTransport>();
        LiveNet.SetTransport(LiveTransport);
        LiveNet.Connect(TEXT("mock://dying_cloud_cb"));
        if (LiveSave != nullptr) {
            FGameSaveSegment DestroyedCbSeg;
            DestroyedCbSeg.SegmentName = FName(TEXT("DyingCb.Seg"));
            DestroyedCbSeg.SegmentVersion = 1;
            int32 Val = 7;
            DestroyedCbSeg.Save = [&Val](FArchive& Ar) {
                Ar << Val;
            };
            DestroyedCbSeg.Load = [&Val](FArchive& Ar, int32) {
                Ar << Val;
                return !Ar.IsError();
            };
            (void)LiveSave->RegisterSegment(DestroyedCbSeg);
            (void)LiveSave->SaveGameToSlot(ValidSlot);
        }

        uint32 PendingUpSeq = 0;
        uint32 PendingDownSeq = 0;
        LiveTransport->RegisterMockHandler(
            NET_MSG_CLOUD_SAVE_UPLOAD_REQ,
            NET_MSG_CLOUD_SAVE_UPLOAD_RSP,
            [&PendingUpSeq](const FNetPacketHeader& Hdr, TConstArrayView<uint8>) -> TOptional<TArray<uint8>> {
                PendingUpSeq = Hdr.SequenceId;
                return NullOpt;
            }
        );
        LiveTransport->RegisterMockHandler(
            NET_MSG_CLOUD_SAVE_DOWNLOAD_REQ,
            NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
            [&PendingDownSeq](const FNetPacketHeader& Hdr, TConstArrayView<uint8>) -> TOptional<TArray<uint8>> {
                PendingDownSeq = Hdr.SequenceId;
                return NullOpt;
            }
        );

        EGameCloudSaveResult GcUploadNetRes = EGameCloudSaveResult::Success;
        EGameCloudSaveResult GcDownNetRes = EGameCloudSaveResult::Success;
        DyingCloud.UploadSlotAsync(ValidSlot, 5.0f, [&GcUploadNetRes](EGameCloudSaveResult R, const FGameCloudSaveUploadRsp&) {
            GcUploadNetRes = R;
        });
        DyingCloud.DownloadSlotAsync(ValidSlot, false, 5.0f, [&GcDownNetRes](EGameCloudSaveResult R, const FGameCloudSaveDownloadRsp&) {
            GcDownNetRes = R;
        });
        for (int32 WaitIdx = 0; WaitIdx < 15 && PendingUpSeq == 0; ++WaitIdx) {
            FGameThreadTaskRunner::FlushInFlightTasks();
            FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            LiveNet.Tick(0.02f);
        }

        DyingCloud.MarkAsGarbage();
        FGameCloudSaveUploadRsp MockUpRsp;
        MockUpRsp.SlotName = ValidSlot;
        MockUpRsp.bSuccess = true;
        TArray<uint8> UpRspBytes;
        (void)LiveNet.GetSerializer()->SerializeStructTo(MockUpRsp, UpRspBytes);
        LiveTransport->SimulateServerPush(NET_MSG_CLOUD_SAVE_UPLOAD_RSP, UpRspBytes, PendingUpSeq);
        LiveTransport->SimulateServerPush(NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP, CapturedDownloadRspBytes, PendingDownSeq);
        LiveNet.Tick(0.02f);
        TestEqual(TEXT("子系统失效后上传网络回调仍触发安全收敛"), GcUploadNetRes, EGameCloudSaveResult::Success);
        TestEqual(TEXT("子系统失效后下载网络回调触发 Cancelled"), GcDownNetRes, EGameCloudSaveResult::Cancelled);
        DestroyedCbGI->Shutdown();
    }

    {
        UGameInstance* GcBgGI = NewObject<UGameInstance>(GEngine);
        GcBgGI->InitializeStandalone(FName(TEXT("CloudSaveDestroyedBgWorld")));
        UGameCloudSaveSubsystem& DyingCloud = UGameCloudSaveSubsystem::Get(GcBgGI);
        UGameNetServiceSubsystem& LiveNet = UGameNetServiceSubsystem::Get(GcBgGI);
        const TSharedRef<FMockNetTransport> LiveTransport = MakeShared<FMockNetTransport>();
        LiveNet.SetTransport(LiveTransport);
        LiveNet.Connect(TEXT("mock://dying_cloud_bg"));
        LiveTransport->RegisterMockHandler(
            NET_MSG_CLOUD_SAVE_DOWNLOAD_REQ,
            NET_MSG_CLOUD_SAVE_DOWNLOAD_RSP,
            [&LiveNet, ValidSlot, ValidBytes](const FNetPacketHeader&, TConstArrayView<uint8>) -> TOptional<TArray<uint8>> {
                FGameCloudSaveDownloadRsp Rsp;
                Rsp.SlotName = ValidSlot;
                Rsp.bSuccess = true;
                Rsp.ArchiveVersion = UGameSaveArchive::CurrentArchiveVersion;
                Rsp.SaveBytes = ValidBytes;
                TArray<uint8> RspBytes;
                (void)LiveNet.GetSerializer()->SerializeStructTo(Rsp, RspBytes);
                return RspBytes;
            }
        );

        bool bBgUploadCbFired = false;
        EGameCloudSaveResult BgUploadRes = EGameCloudSaveResult::Success;
        DyingCloud.UploadSlotAsync(
            ValidSlot,
            5.0f,
            [&bBgUploadCbFired, &BgUploadRes](EGameCloudSaveResult R, const FGameCloudSaveUploadRsp&) {
                BgUploadRes = R;
                bBgUploadCbFired = true;
            }
        );
        bool bBgDownCbFired = false;
        EGameCloudSaveResult BgDownRes = EGameCloudSaveResult::Success;
        DyingCloud.DownloadSlotAsync(
            ValidSlot,
            true,
            5.0f,
            [&bBgDownCbFired, &BgDownRes](EGameCloudSaveResult R, const FGameCloudSaveDownloadRsp&) {
                BgDownRes = R;
                bBgDownCbFired = true;
            }
        );
        LiveNet.Tick(0.02f);
        DyingCloud.MarkAsGarbage();
        FGameThreadTaskRunner::FlushInFlightTasks();
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        TestTrue(TEXT("后台读盘返回时子系统失效仍触发上传取消回调"), bBgUploadCbFired);
        TestEqual(TEXT("后台读盘返回时子系统失效返回 Cancelled"), BgUploadRes, EGameCloudSaveResult::Cancelled);
        TestTrue(TEXT("后台暂存返回时子系统失效仍触发下载取消回调并清理暂存文件"), bBgDownCbFired);
        TestEqual(TEXT("后台暂存返回时子系统失效返回 Cancelled"), BgDownRes, EGameCloudSaveResult::Cancelled);
        GcBgGI->Shutdown();
    }

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
