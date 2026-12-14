/**
 * @file FGameErrorTest.cpp
 * @brief FGameError 与 TGameResult 单元测试（错误契约、严重性判定与强类型状态流转）
 */

#include "Types/FGameError.h"
#include "Types/TGameResult.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameErrorContractAndSeverityTest,
    "Game.Core.Result.Error.ContractAndSeverity",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FGameError 工厂构造、状态判定与诊断文案输出
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameErrorContractAndSeverityTest::RunTest([[maybe_unused]] const FString& Parameters) {
    const FGameError SuccessErr;
    const FGameError DefaultErr;
    TestEqual(TEXT("默认构造互相相等"), DefaultErr, SuccessErr);
    TestEqual(TEXT("默认构造 ModuleId 为 Core"), DefaultErr.ModuleId, Game::ModuleId::Core);
    TestTrue(TEXT("默认构造属于成功态"), SuccessErr.IsOk());
    TestFalse(TEXT("默认构造不属于错误态"), SuccessErr.IsError());
    TestFalse(TEXT("默认构造不属于致命态"), SuccessErr.IsCritical());
    TestEqual(TEXT("默认构造错误码为 0"), SuccessErr.ErrorCode, 0);
    TestEqual(TEXT("默认构造严重级别为 Success"), SuccessErr.Severity, EGameErrorSeverity::Success);
    TestEqual(TEXT("Debug 模块 ID 正确"), Game::ModuleId::Debug, 12);

    const FGameError StringCtorErr(TEXT("LiteralMsg"));
    TestEqual(TEXT("字符串构造消息一致"), StringCtorErr.Message, FString(TEXT("LiteralMsg")));
    TestEqual(TEXT("字符串构造默认码为 OperationFailed"), StringCtorErr.ErrorCode, Game::CommonErrorCodes::OperationFailed);

    const FGameError WarningErr = FGameError::Make(
        Game::ModuleId::Core,
        1001,
        TEXT("MemoryThresholdExceeded"),
        EGameErrorSeverity::Warning
    );
    TestTrue(TEXT("Warning 属于错误态"), WarningErr.IsError());
    TestFalse(TEXT("Warning 不属于成功态"), WarningErr.IsOk());
    TestFalse(TEXT("Warning 不属于致命态"), WarningErr.IsCritical());
    TestEqual(TEXT("模块 ID 正确"), WarningErr.ModuleId, Game::ModuleId::Core);
    TestEqual(TEXT("错误码正确"), WarningErr.ErrorCode, 1001);
    TestEqual(TEXT("错误消息一致"), WarningErr.Message, TEXT("MemoryThresholdExceeded"));

    const FGameError UnifiedOrderErr(
        Game::ModuleId::Core,
        1002,
        TEXT("UnifiedParamOrder"),
        EGameErrorSeverity::Warning
    );
    TestEqual(TEXT("全参构造严重级别正确"), UnifiedOrderErr.Severity, EGameErrorSeverity::Warning);
    TestEqual(TEXT("全参构造消息一致"), UnifiedOrderErr.Message, FString(TEXT("UnifiedParamOrder")));

    const FGameError EnrichedLValue = WarningErr.WithContext(TEXT("InnerStage"));
    TestEqual(TEXT("左值 WithContext 正确追加上下文"), EnrichedLValue.Message, FString(TEXT("MemoryThresholdExceeded [InnerStage]")));

    const FGameError EnrichedRValue = FGameError(TEXT("Initial")).WithContext(TEXT("OuterStage"));
    TestEqual(TEXT("右值 WithContext 正确追加上下文"), EnrichedRValue.Message, FString(TEXT("Initial [OuterStage]")));

    const FGameError EmptyCtxErr = WarningErr.WithContext(TEXT(""));
    TestEqual(TEXT("空上下文不修改消息"), EmptyCtxErr.Message, WarningErr.Message);

    const FGameError EmptyInitWithCtx = FGameError().WithContext(TEXT("StandaloneCtx"));
    TestEqual(TEXT("初始空消息追加上下文直接使用上下文文本"), EmptyInitWithCtx.Message, FString(TEXT("StandaloneCtx")));

    const FGameError CriticalErr = FGameError::Make(
        Game::ModuleId::Net,
        5000,
        TEXT("SocketDisconnectedFatal"),
        EGameErrorSeverity::Critical
    );
    TestTrue(TEXT("Critical 属于致命态"), CriticalErr.IsCritical());
    TestTrue(TEXT("Critical 属于错误态"), CriticalErr.IsError());

    const FString Formatted = CriticalErr.ToString();
    TestTrue(TEXT("诊断文本包含模块名称与 ID"), Formatted.Contains(TEXT("模块:网络(2)")));
    TestTrue(TEXT("诊断文本包含错误码"), Formatted.Contains(TEXT("错误码:5000")));
    TestTrue(TEXT("诊断文本包含严重级别"), Formatted.Contains(TEXT("级别:严重")));
    TestTrue(TEXT("诊断文本包含 Message"), Formatted.Contains(TEXT("SocketDisconnectedFatal")));

    const int32 AllModuleIds[] = {
        Game::ModuleId::Core,
        Game::ModuleId::Net,
        Game::ModuleId::Asset,
        Game::ModuleId::Feedback,
        Game::ModuleId::Pool,
        Game::ModuleId::Spatial,
        Game::ModuleId::Message,
        Game::ModuleId::Flow,
        Game::ModuleId::Logging,
        Game::ModuleId::Data,
        Game::ModuleId::Gameplay,
        Game::ModuleId::Debug,
        Game::ModuleId::Input,
        9999
    };
    for (int32 ModId : AllModuleIds) {
        const FString ModStr = FGameError::Make(ModId, 1, TEXT("M"), EGameErrorSeverity::Info).ToString();
        TestTrue(TEXT("每个模块 ID 均能格式化出有效中文诊断字符串"), ModStr.Contains(TEXT("模块:")));
    }
    TestTrue(TEXT("Warning 严重级别格式化正确"), FGameError::Make(Game::ModuleId::Core, 2, TEXT("W"), EGameErrorSeverity::Warning).ToString().Contains(TEXT("级别:警告")));
    TestTrue(TEXT("Success 严重级别格式化正确"), FGameError().ToString().Contains(TEXT("级别:成功")));
    TestTrue(
        TEXT("未知严重级别回退中文名称"),
        FGameError::Make(Game::ModuleId::Core, 3, TEXT("U"), static_cast<EGameErrorSeverity>(255)).ToString().Contains(TEXT("级别:未知"))
    );
    const FGameError RvalueCtx = FGameError::Make(Game::ModuleId::Core, 4, TEXT("Root")).WithContext(TEXT("Layer"));
    TestEqual(TEXT("右值 WithContext 追加上下文准确"), RvalueCtx.Message, FString(TEXT("Root [Layer]")));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameErrorResultIntegrationTest,
    "Game.Core.Result.Error.ResultIntegration",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FGameError 与 TGameResult 强类型结果容器深度集成
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameErrorResultIntegrationTest::RunTest([[maybe_unused]] const FString& Parameters) {
    const auto SuccessResult = TGameResult<int32>::Success(1024);
    TestTrue(TEXT("结果容器处于成功态"), SuccessResult.IsSuccess());
    TestFalse(TEXT("结果容器非失败态"), SuccessResult.IsFailure());
    TestEqual(TEXT("成功载荷获取准确"), SuccessResult.GetValue(), 1024);

    const FGameError ExpectedError = FGameError::Make(
        Game::ModuleId::Asset,
        404,
        TEXT("AssetNotFound"),
        EGameErrorSeverity::Error
    );
    const auto FailureResult = TGameResult<int32>::Failure(ExpectedError);
    TestTrue(TEXT("结果容器处于失败态"), FailureResult.IsFailure());
    TestFalse(TEXT("结果容器非成功态"), FailureResult.IsSuccess());
    TestEqual(TEXT("提取错误对象与预期精确一致"), FailureResult.GetError(), ExpectedError);
    TestEqual(TEXT("回退值生效"), FailureResult.GetValueOr(999), 999);

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
