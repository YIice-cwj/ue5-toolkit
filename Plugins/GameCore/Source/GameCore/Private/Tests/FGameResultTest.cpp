/**
 * @file FGameResultTest.cpp
 * @brief TGameResult 无异常强类型结果模型单元测试
 */

#include "Types/TGameResult.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameResultSuccessAndMoveTest,
    "Game.Core.Result.GameResult.SuccessAndMove",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 TGameResult 成功态构造、可变修改、回退取值及仅可移动载荷提取
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameResultSuccessAndMoveTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TGameResult<int32, FString> SuccessResult = TGameResult<int32, FString>::Success(42);
    TestTrue(TEXT("IsSuccess 为真"), SuccessResult.IsSuccess());
    TestFalse(TEXT("IsFailure 为假"), SuccessResult.IsFailure());
    TestTrue(TEXT("显式布尔转换为真"), static_cast<bool>(SuccessResult));
    TestEqual(TEXT("GetValue 等于构造值"), SuccessResult.GetValue(), 42);
    TestEqual(TEXT("成功态 GetValueOr 返回真实值而非回退值"), SuccessResult.GetValueOr(999), 42);

    SuccessResult.GetMutableValue() = 108;
    TestEqual(TEXT("GetMutableValue 原地修改生效"), SuccessResult.GetValue(), 108);
    TestEqual(TEXT("operator* 读取值精确匹配"), *SuccessResult, 108);
    *SuccessResult = 200;
    TestEqual(TEXT("operator* 可变解引用修改生效"), SuccessResult.GetValue(), 200);

    struct FTestPayload {
        int32 Code = 0;
    };
    TGameResult<FTestPayload, FString> PayloadResult = TGameResult<FTestPayload, FString>::Success(FTestPayload{333});
    TestEqual(TEXT("operator-> 访问结构体成员有效"), PayloadResult->Code, 333);
    PayloadResult->Code = 444;
    TestEqual(TEXT("operator-> 修改结构体成员生效"), PayloadResult->Code, 444);

    TGameResult<TUniquePtr<int32>, FString> MoveOnlyResult =
        TGameResult<TUniquePtr<int32>, FString>::Success(MakeUnique<int32>(777));
    TestTrue(TEXT("仅移动类型成功态有效"), MoveOnlyResult.IsSuccess());
    TUniquePtr<int32> ExtractedPtr = MoveOnlyResult.ExtractValue();
    TestNotNull(TEXT("ExtractValue 移出独占指针非空"), ExtractedPtr.Get());
    if (ExtractedPtr.IsValid()) {
        TestEqual(TEXT("ExtractValue 移出数据精确一致"), *ExtractedPtr, 777);
    }

    TGameResult<TUniquePtr<int32>, FString> MoveOnlyOk =
        TGameResult<TUniquePtr<int32>, FString>::Success(MakeUnique<int32>(555));
    TUniquePtr<int32> UnwrappedOk = MoveTemp(MoveOnlyOk).GetValueOr(MakeUnique<int32>(0));
    TestNotNull(TEXT("MoveTemp(Result).GetValueOr 成功解包"), UnwrappedOk.Get());
    if (UnwrappedOk.IsValid()) {
        TestEqual(TEXT("GetValueOr 移出数据正确"), *UnwrappedOk, 555);
    }

    TGameResult<TUniquePtr<int32>, FString> MoveOnlyFailed =
        TGameResult<TUniquePtr<int32>, FString>::Failure(TEXT("Failed"));
    TUniquePtr<int32> UnwrappedFallback = MoveTemp(MoveOnlyFailed).GetValueOr(MakeUnique<int32>(999));
    TestNotNull(TEXT("MoveTemp(Result).GetValueOr 失败时解包回退值"), UnwrappedFallback.Get());
    if (UnwrappedFallback.IsValid()) {
        TestEqual(TEXT("GetValueOr 失败解包回退值正确"), *UnwrappedFallback, 999);
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameResultFailureAndHomogeneousTest,
    "Game.Core.Result.GameResult.FailureAndHomogeneousTypes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 TGameResult 失败态行为、错误提取以及相同成功/错误类型实例化无歧义
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameResultFailureAndHomogeneousTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TGameResult<int32, FString> FailedResult = TGameResult<int32, FString>::Failure(TEXT("ERR_TIMEOUT"));
    TestFalse(TEXT("失败态 IsSuccess 为假"), FailedResult.IsSuccess());
    TestTrue(TEXT("失败态 IsFailure 为真"), FailedResult.IsFailure());
    TestFalse(TEXT("失败态显式布尔转换为假"), static_cast<bool>(FailedResult));
    TestEqual(TEXT("失败态 GetValueOr 返回回退值"), FailedResult.GetValueOr(-1), -1);
    TestEqual(TEXT("GetError 返回精确错误信息"), FailedResult.GetError(), FString(TEXT("ERR_TIMEOUT")));

    const FString ExtractedErr = FailedResult.ExtractError();
    TestEqual(TEXT("ExtractError 提取错误信息一致"), ExtractedErr, FString(TEXT("ERR_TIMEOUT")));

    const TGameResult<FString, FString> HomogeneousOk = TGameResult<FString, FString>::Success(TEXT("PayloadText"));
    const TGameResult<FString, FString> HomogeneousErr = TGameResult<FString, FString>::Failure(TEXT("PayloadText"));
    TestTrue(TEXT("同构类型 Success 分支正确识别"), HomogeneousOk.IsSuccess() && !HomogeneousOk.IsFailure());
    TestTrue(TEXT("同构类型 Failure 分支正确识别"), HomogeneousErr.IsFailure() && !HomogeneousErr.IsSuccess());
    TestEqual(TEXT("同构类型成功载荷读取无误"), HomogeneousOk.GetValue(), FString(TEXT("PayloadText")));
    TestEqual(TEXT("同构类型失败载荷读取无误"), HomogeneousErr.GetError(), FString(TEXT("PayloadText")));

    struct FNonDefaultConstructibleError {
        int32 Code;
        explicit FNonDefaultConstructibleError(int32 InCode)
            : Code(InCode) {
        }
    };
    const TGameResult<void, FNonDefaultConstructibleError> VoidOk =
        TGameResult<void, FNonDefaultConstructibleError>::Success();
    TestTrue(TEXT("TGameResult<void> 支持无默认构造函数的 ErrorType 且成功态零开销"), VoidOk.IsSuccess());

    const TGameResult<void, FNonDefaultConstructibleError> VoidErr =
        TGameResult<void, FNonDefaultConstructibleError>::Failure(FNonDefaultConstructibleError(503));
    TestTrue(TEXT("TGameResult<void> 失败态正确保存无默认构造错误对象"), VoidErr.IsFailure());
    TestEqual(TEXT("TGameResult<void> 提取无默认构造错误码一致"), VoidErr.GetError().Code, 503);

    auto InnerFailInt = []() -> TGameResult<int32> {
        return TGameResult<int32>::Failure(404, TEXT("ResourceMissing"));
    };
    auto OuterPropagateToString = [&InnerFailInt]() -> TGameResult<FString> {
        TGameResult<int32> LValueResult = InnerFailInt();
        GAME_TRY_CTX(LValueResult, TEXT("OuterStringStage"));
        return TGameResult<FString>::Success(TEXT("Unreachable"));
    };
    auto TopPropagateToVoid = [&OuterPropagateToString]() -> TGameResult<void> {
        GAME_TRY_CTX(OuterPropagateToString(), TEXT("TopVoidStage"));
        return TGameResult<void>::Success();
    };

    const TGameResult<void> PropagatedVoid = TopPropagateToVoid();
    TestTrue(TEXT("GAME_TRY_CTX 支持左值与跨不同 TSuccess/void 返回类型链式传播失败"), PropagatedVoid.IsFailure());
    TestEqual(TEXT("跨类型传播后错误码保持一致"), PropagatedVoid.GetError().ErrorCode, 404);
    TestTrue(
        TEXT("跨类型传播后错误消息包含两层调用栈上下文"),
        PropagatedVoid.GetError().Message.Contains(TEXT("OuterStringStage")) &&
            PropagatedVoid.GetError().Message.Contains(TEXT("TopVoidStage"))
    );

    auto ConstRefPropagate = []() -> TGameResult<int32> {
        const TGameResult<FString> ConstFailed = TGameResult<FString>::Failure(502, TEXT("ConstFail"));
        GAME_TRY(ConstFailed);
        return TGameResult<int32>::Success(1);
    };
    const TGameResult<int32> ConstTryResult = ConstRefPropagate();
    TestTrue(TEXT("GAME_TRY 支持常量左值引用向上传播"), ConstTryResult.IsFailure());
    TestEqual(TEXT("常量引用传播错误码一致"), ConstTryResult.GetError().ErrorCode, 502);
    TestEqual(TEXT("常量引用传播错误文案一致"), ConstTryResult.GetError().Message, FString(TEXT("ConstFail")));

    TGameResult<int32> DefaultErrorResult = TGameResult<int32>::Failure(FGameError(TEXT("DefaultErrorMsg")));
    static_assert(std::is_same_v<typename decltype(DefaultErrorResult)::ErrorType, FGameError>, "TGameResult 默认错误载荷必须为 FGameError");
    TestTrue(TEXT("单实参模板 TGameResult<int32> 默认采用 FGameError"), DefaultErrorResult.IsFailure());
    TestEqual(TEXT("FGameError 字符串构造器信息正确"), DefaultErrorResult.GetError().Message, FString(TEXT("DefaultErrorMsg")));
    TestEqual(TEXT("默认模块 ID 为 Core"), DefaultErrorResult.GetError().ModuleId, Game::ModuleId::Core);

    const TGameResult<int32> ConvenienceErr2 = TGameResult<int32>::Failure(400, TEXT("BadParam"));
    TestEqual(TEXT("两参数 Failure 错误码正确"), ConvenienceErr2.GetError().ErrorCode, 400);
    TestEqual(TEXT("两参数 Failure 错误文案正确"), ConvenienceErr2.GetError().Message, FString(TEXT("BadParam")));

    const TGameResult<int32> ConvenienceErr4 = TGameResult<int32>::Failure(
        Game::ModuleId::Data, 401, TEXT("CritData"), EGameErrorSeverity::Critical);
    TestEqual(TEXT("四参数 Failure 模块 ID 正确"), ConvenienceErr4.GetError().ModuleId, Game::ModuleId::Data);
    TestEqual(TEXT("四参数 Failure 错误码正确"), ConvenienceErr4.GetError().ErrorCode, 401);
    TestEqual(TEXT("四参数 Failure 级别正确"), ConvenienceErr4.GetError().Severity, EGameErrorSeverity::Critical);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameResultMonadicOperatorsTest,
    "Game.Core.Result.GameResult.MonadicOperators",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 TGameResult Monadic 链式算子 (AndThen, Map, MapError, OrElse) 及仅移动右值支持
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameResultMonadicOperatorsTest::RunTest([[maybe_unused]] const FString& Parameters) {
    const TGameResult<int32> InitialOk = TGameResult<int32>::Success(21);
    const TGameResult<int32> MappedOk = InitialOk.Map([](int32 V) { return V * 2; });
    TestTrue(TEXT("Map 变换后保持成功态"), MappedOk.IsSuccess());
    TestEqual(TEXT("Map 变换后值翻倍为 42"), MappedOk.GetValue(), 42);

    const TGameResult<void> MappedToVoid = InitialOk.Map([](int32) {});
    TestTrue(TEXT("Map 映射为 void 返回成功态 TGameResult<void>"), MappedToVoid.IsSuccess());

    const TGameResult<int32> InitialFail = TGameResult<int32>::Failure(500, TEXT("InternalErr"));
    bool bMapInvokedOnFail = false;
    const TGameResult<int32> MappedFail = InitialFail.Map([&bMapInvokedOnFail](int32 V) {
        bMapInvokedOnFail = true;
        return V * 2;
    });
    TestFalse(TEXT("失败态 Map 不执行闭包"), bMapInvokedOnFail);
    TestTrue(TEXT("失败态 Map 保持失败"), MappedFail.IsFailure());
    TestEqual(TEXT("失败态 Map 错误码保持不变"), MappedFail.GetError().ErrorCode, 500);

    const TGameResult<FString> ChainedOk = TGameResult<int32>::Success(100)
        .AndThen([](int32 V) -> TGameResult<float> {
            return TGameResult<float>::Success(static_cast<float>(V) * 0.5f);
        })
        .AndThen([](float V) -> TGameResult<FString> {
            return TGameResult<FString>::Success(FString::Printf(TEXT("Val=%.1f"), V));
        });
    TestTrue(TEXT("AndThen 连续两级链式调用成功"), ChainedOk.IsSuccess());
    TestEqual(TEXT("AndThen 最终计算结果符合预期"), ChainedOk.GetValue(), FString(TEXT("Val=50.0")));

    const TGameResult<FString> ShortCircuited = TGameResult<int32>::Success(100)
        .AndThen([](int32) -> TGameResult<float> {
            return TGameResult<float>::Failure(403, TEXT("ForbiddenMiddle"));
        })
        .AndThen([](float) -> TGameResult<FString> {
            return TGameResult<FString>::Success(TEXT("ShouldNotReach"));
        });
    TestTrue(TEXT("中间步骤失败时 AndThen 链路自动短路"), ShortCircuited.IsFailure());
    TestEqual(TEXT("短路后错误码来自中间失败步骤"), ShortCircuited.GetError().ErrorCode, 403);
    TestEqual(TEXT("短路后错误消息来自中间步骤"), ShortCircuited.GetError().Message, FString(TEXT("ForbiddenMiddle")));

    const TGameResult<int32, FString> CustomErrResult = InitialFail.MapError([](const FGameError& Err) {
        return FString::Printf(TEXT("Mapped[%d]:%s"), Err.ErrorCode, *Err.Message);
    });
    TestTrue(TEXT("MapError 转换后为失败态"), CustomErrResult.IsFailure());
    TestEqual(TEXT("MapError 生成新错误格式"), CustomErrResult.GetError(), FString(TEXT("Mapped[500]:InternalErr")));

    const TGameResult<int32> Recovered = InitialFail.OrElse([](const FGameError& Err) {
        if (Err.ErrorCode == 500) {
            return TGameResult<int32>::Success(999);
        }
        return TGameResult<int32>::Failure(Err);
    });
    TestTrue(TEXT("OrElse 成功将 500 错误降级转正为成功态"), Recovered.IsSuccess());
    TestEqual(TEXT("OrElse 恢复后的兜底数值正确"), Recovered.GetValue(), 999);

    const TGameResult<int32> UnneededRecovery = InitialOk.OrElse([](const FGameError&) {
        return TGameResult<int32>::Success(0);
    });
    TestEqual(TEXT("成功态调用 OrElse 原样保留"), UnneededRecovery.GetValue(), 21);

    const TGameResult<void> VoidStart = TGameResult<void>::Success();
    const TGameResult<int32> VoidToVal = VoidStart.Map([]() { return 123; });
    TestTrue(TEXT("void.Map 返回成功态"), VoidToVal.IsSuccess());
    TestEqual(TEXT("void.Map 生成新值"), VoidToVal.GetValue(), 123);

    const TGameResult<int32> VoidAndThen = VoidStart.AndThen([]() -> TGameResult<int32> {
        return TGameResult<int32>::Success(456);
    });
    TestTrue(TEXT("void.AndThen 成功"), VoidAndThen.IsSuccess());
    TestEqual(TEXT("void.AndThen 生成新值"), VoidAndThen.GetValue(), 456);

    const TGameResult<void> VoidFail = TGameResult<void>::Failure(400, TEXT("VoidFail"));
    const TGameResult<void> VoidRecovered = VoidFail.OrElse([](const FGameError&) {
        return TGameResult<void>::Success();
    });
    TestTrue(TEXT("void.OrElse 成功恢复"), VoidRecovered.IsSuccess());

    TGameResult<TUniquePtr<int32>, FString> MoveOnlyStart =
        TGameResult<TUniquePtr<int32>, FString>::Success(MakeUnique<int32>(888));
    TGameResult<int32, FString> MoveOnlyFinal = MoveTemp(MoveOnlyStart)
        .Map([](TUniquePtr<int32> Ptr) {
            return *Ptr + 12;
        });
    TestTrue(TEXT("仅移动类型通过右值重载成功完成零拷贝 Map 链式流转"), MoveOnlyFinal.IsSuccess());
    TestEqual(TEXT("仅移动类型解引用计算值精确匹配 (888+12=900)"), MoveOnlyFinal.GetValue(), 900);

    {
        const TGameResult<int32> ValueFail = TGameResult<int32>::Failure(501, TEXT("ValFail"));
        TestEqual(
            TEXT("TGameResult<int32> 左值 AndThen 失败透传错误码"),
            ValueFail.AndThen([](int32 V) { return TGameResult<int32>::Success(V); }).GetError().ErrorCode,
            501
        );
        TestEqual(
            TEXT("TGameResult<int32> 左值 AndThen 转换为 void 失败透传错误码"),
            ValueFail.AndThen([](int32) { return TGameResult<void>::Success(); }).GetError().ErrorCode,
            501
        );

        const TGameResult<void> VoidFailConst = TGameResult<void>::Failure(502, TEXT("VoidConstFail"));
        TestEqual(
            TEXT("TGameResult<void> 左值 AndThen 失败透传错误码"),
            VoidFailConst.AndThen([]() { return TGameResult<int32>::Success(1); }).GetError().ErrorCode,
            502
        );
        TestEqual(
            TEXT("TGameResult<void> 左值 Map 失败透传错误码"),
            VoidFailConst.Map([]() { return 1; }).GetError().ErrorCode,
            502
        );
        TestTrue(
            TEXT("TGameResult<void> 左值 OrElse 成功态原样返回"),
            TGameResult<void>::Success().OrElse([](const FGameError&) {
                return TGameResult<void>::Failure(599, TEXT("Unused"));
            }).IsSuccess()
        );
    }

    {
        struct FConstAccessPayload {
            int32 Code = 0;
        };
        const TGameResult<FConstAccessPayload, FString> ConstPayload =
            TGameResult<FConstAccessPayload, FString>::Success(FConstAccessPayload{707});
        TestEqual(TEXT("const operator* 读取值正确"), (*ConstPayload).Code, 707);
        TestEqual(TEXT("const operator-> 读取成员正确"), ConstPayload->Code, 707);

        const TGameResult<int32, FString> ConstOk = TGameResult<int32, FString>::Success(10);
        const TGameResult<int32, int32> ConstMappedOkErr = ConstOk.MapError([](const FString& E) {
            return E.Len();
        });
        TestTrue(TEXT("左值成功态 MapError 透传成功值"), ConstMappedOkErr.IsSuccess());
        TestEqual(TEXT("左值成功态 MapError 值不变"), ConstMappedOkErr.GetValue(), 10);

        TGameResult<int32, FString> RValOk = TGameResult<int32, FString>::Success(11);
        const TGameResult<int32, int32> RValMappedErr = MoveTemp(RValOk).MapError([](FString&& E) {
            return E.Len();
        });
        TestTrue(TEXT("右值成功态 MapError 透传成功值"), RValMappedErr.IsSuccess());
        TestEqual(TEXT("右值成功态 MapError 值不变"), RValMappedErr.GetValue(), 11);

        const TGameResult<int32, int32> RValFailMapped = TGameResult<int32, FString>::Failure(TEXT("Err"))
            .MapError([](FString&& E) { return E.Len(); });
        TestTrue(TEXT("右值失败态 MapError 保留失败态"), RValFailMapped.IsFailure());
        TestEqual(TEXT("右值失败态 MapError 转换值正确"), RValFailMapped.GetError(), 3);

        const TGameResult<void, FString> RValVoidOk = TGameResult<int32, FString>::Success(12)
            .Map([](int32&&) {});
        TestTrue(TEXT("右值成功态 Map(void) 成功"), RValVoidOk.IsSuccess());

        const TGameResult<void, FString> RValVoidFail = TGameResult<int32, FString>::Failure(TEXT("VoidMapErr"))
            .Map([](int32&&) {});
        TestTrue(TEXT("右值失败态 Map(void) 失败"), RValVoidFail.IsFailure());
        TestEqual(TEXT("右值失败态 Map(void) 错误一致"), RValVoidFail.GetError(), FString(TEXT("VoidMapErr")));

        const TGameResult<int32, FString> RValOrElseOk = TGameResult<int32, FString>::Success(25)
            .OrElse([](FString&&) { return TGameResult<int32, FString>::Success(0); });
        TestEqual(TEXT("右值成功态 OrElse 原样保留"), RValOrElseOk.GetValue(), 25);

        const TGameResult<int32, FString> RValOrElseFail = TGameResult<int32, FString>::Failure(TEXT("Rec"))
            .OrElse([](FString&&) { return TGameResult<int32, FString>::Success(88); });
        TestEqual(TEXT("右值失败态 OrElse 恢复成功"), RValOrElseFail.GetValue(), 88);

        const TGameResult<void> VoidOk = TGameResult<void>::Success();
        TestTrue(TEXT("void 成功态 operator bool 为 true"), static_cast<bool>(VoidOk));
        const TGameResult<void> VoidCritFail = TGameResult<void>::Failure(
            Game::ModuleId::Net,
            504,
            TEXT("GatewayTimeout"),
            EGameErrorSeverity::Critical
        );
        TestFalse(TEXT("void 失败态 operator bool 为 false"), static_cast<bool>(VoidCritFail));
        TestEqual(TEXT("void 四参数 Failure 模块一致"), VoidCritFail.GetError().ModuleId, Game::ModuleId::Net);

        TGameResult<void, FString> VoidErrExtract = TGameResult<void, FString>::Failure(TEXT("ExtractMe"));
        TestEqual(TEXT("void ExtractError 提取正确"), VoidErrExtract.ExtractError(), FString(TEXT("ExtractMe")));

        TestEqual(
            TEXT("void 右值 AndThen 成功"),
            TGameResult<void, FString>::Success().AndThen([]() {
                return TGameResult<int32, FString>::Success(321);
            }).GetValue(),
            321
        );
        TestEqual(
            TEXT("void 右值 AndThen 失败透传"),
            TGameResult<void, FString>::Failure(TEXT("VAndFail")).AndThen([]() {
                return TGameResult<int32, FString>::Success(1);
            }).GetError(),
            FString(TEXT("VAndFail"))
        );

        TestTrue(
            TEXT("void 左值 Map->void 成功"),
            VoidOk.Map([]() {}).IsSuccess()
        );
        TestEqual(
            TEXT("void 左值 Map->void 失败透传"),
            TGameResult<void, FString>::Failure(TEXT("VMV")).Map([]() {}).GetError(),
            FString(TEXT("VMV"))
        );
        TestTrue(
            TEXT("void 右值 Map->void 成功"),
            TGameResult<void, FString>::Success().Map([]() {}).IsSuccess()
        );
        TestEqual(
            TEXT("void 右值 Map->void 失败透传"),
            TGameResult<void, FString>::Failure(TEXT("RVMV")).Map([]() {}).GetError(),
            FString(TEXT("RVMV"))
        );
        TestEqual(
            TEXT("void 右值 Map->int32 成功"),
            TGameResult<void, FString>::Success().Map([]() { return 654; }).GetValue(),
            654
        );
        TestEqual(
            TEXT("void 右值 Map->int32 失败透传"),
            TGameResult<void, FString>::Failure(TEXT("RVMI")).Map([]() { return 1; }).GetError(),
            FString(TEXT("RVMI"))
        );
        TestTrue(
            TEXT("void 左值 MapError 成功透传"),
            VoidOk.MapError([](const FGameError& E) { return E.ErrorCode; }).IsSuccess()
        );
        TestEqual(
            TEXT("void 左值 MapError 失败转换"),
            VoidCritFail.MapError([](const FGameError& E) { return E.ErrorCode; }).GetError(),
            504
        );
        TestTrue(
            TEXT("void 右值 MapError 成功透传"),
            TGameResult<void>::Success().MapError([](FGameError&& E) { return E.ErrorCode; }).IsSuccess()
        );
        TestEqual(
            TEXT("void 右值 MapError 失败转换"),
            TGameResult<void>::Failure(701, TEXT("RME")).MapError([](FGameError&& E) { return E.ErrorCode; }).GetError(),
            701
        );
        TestTrue(
            TEXT("void 右值 OrElse 成功原样返回"),
            TGameResult<void>::Success().OrElse([](FGameError&&) {
                return TGameResult<void>::Failure(999, TEXT("Unused"));
            }).IsSuccess()
        );
        TestTrue(
            TEXT("void 右值 OrElse 失败恢复成功"),
            TGameResult<void>::Failure(702, TEXT("Recoverable")).OrElse([](FGameError&&) {
                return TGameResult<void>::Success();
            }).IsSuccess()
        );
    }

    return true;
}

#endif
