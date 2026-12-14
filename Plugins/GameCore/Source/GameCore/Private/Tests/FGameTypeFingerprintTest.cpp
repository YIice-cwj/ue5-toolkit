/**
 * @file FGameTypeFingerprintTest.cpp
 * @brief 编译期类型指纹与通用哈希/字符串工具单元测试
 */

#include "Types/FGameTypeFingerprint.h"
#include "Types/GameHashUtils.h"
#include "Types/GameIdParseUtils.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace {

struct FFingerprintStructA {
    int32 Value = 0;
};

struct FFingerprintStructB {
    int32 Value = 0;
};

struct FCustomFingerprintedType {
    int32 Id = 0;
};

} // namespace

template <>
struct Game::Core::TGameCustomTypeFingerprint<FCustomFingerprintedType> {
    static constexpr const char* TypeName = "Game.Test.CustomFingerprintedType";
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FFGameTypeFingerprintConstevalTest,
    "Game.Core.Types.TypeFingerprint.ConstevalAndHashUtils",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证编译期类型指纹规范化、自定义名称特化与 GameHashUtils 字符串/整数辅助
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FFGameTypeFingerprintConstevalTest::RunTest([[maybe_unused]] const FString& Parameters) {
    constexpr uint64 IdInt = Game::Core::GetTypeFingerprint<int32>();
    constexpr uint64 IdConstIntRef = Game::Core::GetTypeFingerprint<const int32&>();
    constexpr uint64 IdVolatileIntPtr = Game::Core::GetTypeFingerprint<volatile int32&&>();
    using FInt32Alias = int32;
    constexpr uint64 IdAlias = Game::Core::GetTypeFingerprint<FInt32Alias>();

    TestEqual(TEXT("cv/引用限定符规范化为同一指纹"), IdInt, IdConstIntRef);
    TestEqual(TEXT("右值 volatile 引用规范化为同一指纹"), IdInt, IdVolatileIntPtr);
    TestEqual(TEXT("typedef/using 类型别名生成同一指纹"), IdInt, IdAlias);

    constexpr uint64 IdStructA = Game::Core::GetTypeFingerprint<FFingerprintStructA>();
    constexpr uint64 IdStructB = Game::Core::GetTypeFingerprint<FFingerprintStructB>();
    TestNotEqual(TEXT("不同结构体生成不同指纹"), IdStructA, IdStructB);

    constexpr uint64 IdCustom = Game::Core::GetTypeFingerprint<FCustomFingerprintedType>();
    constexpr uint64 ExpectedCustom = Game::Hash::HashAnsi64(
        "Game.Test.CustomFingerprintedType",
        Game::Hash::StrLenAnsi("Game.Test.CustomFingerprintedType")
    );
    TestEqual(TEXT("TGameCustomTypeFingerprint 特化精确命中显式命名哈希"), IdCustom, ExpectedCustom);

    constexpr uint64 Hash1 = Game::Hash::HashAnsi64("GameCoreHash", 12);
    constexpr uint64 Hash2 = Game::Hash::HashAnsi64("GameCoreHash", 12);
    constexpr uint64 Hash3 = Game::Hash::HashAnsi64("GameCoreHash2", 13);
    TestEqual(TEXT("HashAnsi64 编译期与运行期结果确定一致"), Hash1, Hash2);
    TestNotEqual(TEXT("不同字符串生成不同 64 位哈希"), Hash1, Hash3);

    const char* RuntimeAnsi = "GameCoreRuntimeAnsi";
    const size_t RuntimeLen = Game::Hash::StrLenAnsi(RuntimeAnsi);
    const uint64 RuntimeHash = Game::Hash::HashAnsi64(RuntimeAnsi, RuntimeLen);
    TestEqual(TEXT("运行期 StrLenAnsi 返回精确长度 19"), RuntimeLen, static_cast<size_t>(19));
    TestTrue(TEXT("运行期 HashAnsi64 返回非零散列值"), RuntimeHash != 0ULL);

    const uint32 Folded = Game::Hash::Hash64To32(0x123456789ABCDEF0ULL);
    TestTrue(TEXT("Hash64To32 折叠非零哈希输出"), Folded != 0u);

    uint64 Parsed = 0ULL;
    TestTrue(TEXT("ParseUInt64FromView 解析合法无符号整数成功"), Game::Private::ParseUInt64FromView(FStringView(TEXT("18446744073709551615")), Parsed));
    TestEqual(TEXT("Parsed 精确等于 MAX_uint64"), Parsed, MAX_uint64);
    TestFalse(TEXT("ParseUInt64FromView 拒绝空串"), Game::Private::ParseUInt64FromView(FStringView(), Parsed));
    TestFalse(TEXT("ParseUInt64FromView 拒绝非数字字符"), Game::Private::ParseUInt64FromView(FStringView(TEXT("123abc")), Parsed));
    TestFalse(TEXT("ParseUInt64FromView 拦截 uint64 溢出"), Game::Private::ParseUInt64FromView(FStringView(TEXT("18446744073709551616")), Parsed));

    return true;
}

#endif // WITH_AUTOMATION_TESTS
