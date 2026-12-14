/**
 * @file FConfigSourceBridge.cpp
 * @brief 外部配置源（INI 节与命令行参数）向 FConfigRegistry 的强类型安全注入桥接实现
 */

#include "Config/FConfigSourceBridge.h"

#include "GameplayTagsManager.h"
#include "Misc/ConfigCacheIni.h"

#include <cerrno>
#include <cstdlib>
#include <limits>

#include "Config/FConfigRegistry.h"
#include "Logging/GameCoreLog.h"

namespace {

/**
 * @brief 支持双引号包裹片段的命令行分词器（按空白切分，保留引号内空格）
 * @param Stream 非空原始命令行字符流
 * @return 分词结果数组
 */
TArray<FString> TokenizeQuoteAware(const TCHAR* Stream) {
    TArray<FString> Tokens;
    FString Current;
    bool bInQuotes = false;
    for (const TCHAR* Cursor = Stream; *Cursor != TEXT('\0'); ++Cursor) {
        const TCHAR Ch = *Cursor;
        if (Ch == TEXT('\"')) {
            bInQuotes = !bInQuotes;
            Current.AppendChar(Ch);
            continue;
        }
        if (!bInQuotes && FChar::IsWhitespace(Ch)) {
            if (!Current.IsEmpty()) {
                Tokens.Add(MoveTemp(Current));
                Current.Reset();
            }
            continue;
        }
        Current.AppendChar(Ch);
    }
    if (!Current.IsEmpty()) {
        Tokens.Add(MoveTemp(Current));
    }
    return Tokens;
}

/**
 * @brief 裁剪首尾空白并剥离成对双引号
 * @param Input 原始字符串
 * @return 去引号后的净字符串
 */
FString StripMatchingQuotes(const FString& Input) {
    FString Trimmed = Input.TrimStartAndEnd();
    if (Trimmed.Len() >= 2 && Trimmed.StartsWith(TEXT("\"")) && Trimmed.EndsWith(TEXT("\""))) {
        return Trimmed.Mid(1, Trimmed.Len() - 2);
    }
    return Trimmed;
}

/**
 * @brief 严格解析布尔文本（仅接受 true/false/1/0/yes/no/on/off，拒绝非法文本静默覆写）
 * @param Text 去引号且去除首尾空白后的字符串视图
 * @param OutValue 解析成功时写入布尔值
 * @return 字符串符合严格布尔字面量返回 true
 */
bool TryParseStrictBool(FStringView Text, bool& OutValue) noexcept {
    if (Text.Equals(TEXT("true"), ESearchCase::IgnoreCase)
        || Text.Equals(TEXT("1"), ESearchCase::CaseSensitive)
        || Text.Equals(TEXT("yes"), ESearchCase::IgnoreCase)
        || Text.Equals(TEXT("on"), ESearchCase::IgnoreCase)) {
        OutValue = true;
        return true;
    }
    if (Text.Equals(TEXT("false"), ESearchCase::IgnoreCase)
        || Text.Equals(TEXT("0"), ESearchCase::CaseSensitive)
        || Text.Equals(TEXT("no"), ESearchCase::IgnoreCase)
        || Text.Equals(TEXT("off"), ESearchCase::IgnoreCase)) {
        OutValue = false;
        return true;
    }
    return false;
}

/**
 * @brief 严格解析 64 位有符号整数（要求全字符消费、无前导/尾随垃圾且无溢出）
 * @param CleanValue 去引号后字符串
 * @param OutValue 输出整数
 * @return 解析成功且范围合法返回 true
 */
bool TryParseStrictInt64(const FString& CleanValue, int64& OutValue) noexcept {
    const FString Trimmed = CleanValue.TrimStartAndEnd();
    if (Trimmed.IsEmpty()) {
        return false;
    }
    TCHAR* EndPtr = nullptr;
    errno = 0;
    const int64 Parsed = FCString::Strtoi64(*Trimmed, &EndPtr, 10);
    if (errno == ERANGE || EndPtr == nullptr || EndPtr == *Trimmed || *EndPtr != TEXT('\0')) {
        return false;
    }
    OutValue = Parsed;
    return true;
}

/**
 * @brief 严格解析双精度浮点数（要求全字符消费且数值有限，拒绝 NaN/Inf/尾部垃圾）
 * @param CleanValue 去引号后字符串
 * @param OutValue 输出双精度浮点值
 * @return 解析成功且有限返回 true
 */
bool TryParseStrictDouble(const FString& CleanValue, double& OutValue) noexcept {
    const FString Trimmed = CleanValue.TrimStartAndEnd();
    if (Trimmed.IsEmpty()) {
        return false;
    }
    const auto AnsiValue = StringCast<ANSICHAR>(*Trimmed);
    const ANSICHAR* const StartPtr = AnsiValue.Get();
    ANSICHAR* EndPtr = nullptr;
    errno = 0;
    const double Parsed = std::strtod(StartPtr, &EndPtr);
    if (errno == ERANGE
        || EndPtr == nullptr
        || EndPtr == StartPtr
        || *EndPtr != '\0'
        || static_cast<int32>(EndPtr - StartPtr) != AnsiValue.Length()
        || !FMath::IsFinite(Parsed)) {
        return false;
    }
    OutValue = Parsed;
    return true;
}

/**
 * @brief 解析目标类型写入变体并写入注册表，返回写入结果状态
 * @param Registry 目标配置注册表
 * @param KeyName 配置键名
 * @param TypeTag 类型标识
 * @param CleanValue 去引号后的配置值文本
 * @param bOutParseValid 若文本语法解析通过则置为 true
 * @return FConfigRegistry 写入状态码
 */
ESetConfigResult TrySetTypedValue(
    FConfigRegistry& Registry,
    const FName& KeyName,
    FStringView TypeTag,
    const FString& CleanValue,
    bool& bOutParseValid
) {
    bOutParseValid = false;
    if (TypeTag.Equals(TEXT("bool"), ESearchCase::IgnoreCase)) {
        bool Parsed = false;
        bOutParseValid = TryParseStrictBool(CleanValue.TrimStartAndEnd(), Parsed);
        return bOutParseValid ? Registry.SetConfig<bool>(KeyName, Parsed) : ESetConfigResult::RejectedInvalidKey;
    }
    if (TypeTag.Equals(TEXT("int32"), ESearchCase::IgnoreCase) || TypeTag.Equals(TEXT("int"), ESearchCase::IgnoreCase)) {
        int64 Parsed64 = 0;
        if (!TryParseStrictInt64(CleanValue, Parsed64)
            || Parsed64 < static_cast<int64>(std::numeric_limits<int32>::min())
            || Parsed64 > static_cast<int64>(std::numeric_limits<int32>::max())) {
            return ESetConfigResult::RejectedInvalidKey;
        }
        bOutParseValid = true;
        return Registry.SetConfig<int32>(KeyName, static_cast<int32>(Parsed64));
    }
    if (TypeTag.Equals(TEXT("int64"), ESearchCase::IgnoreCase)) {
        int64 Parsed64 = 0;
        bOutParseValid = TryParseStrictInt64(CleanValue, Parsed64);
        return bOutParseValid ? Registry.SetConfig<int64>(KeyName, Parsed64) : ESetConfigResult::RejectedInvalidKey;
    }
    if (TypeTag.Equals(TEXT("float"), ESearchCase::IgnoreCase)) {
        double ParsedDouble = 0.0;
        if (!TryParseStrictDouble(CleanValue, ParsedDouble)) {
            return ESetConfigResult::RejectedInvalidKey;
        }
        const float ParsedFloat = static_cast<float>(ParsedDouble);
        if (!FMath::IsFinite(ParsedFloat)) {
            return ESetConfigResult::RejectedInvalidKey;
        }
        bOutParseValid = true;
        return Registry.SetConfig<float>(KeyName, ParsedFloat);
    }
    if (TypeTag.Equals(TEXT("double"), ESearchCase::IgnoreCase)) {
        double ParsedDouble = 0.0;
        bOutParseValid = TryParseStrictDouble(CleanValue, ParsedDouble);
        return bOutParseValid ? Registry.SetConfig<double>(KeyName, ParsedDouble) : ESetConfigResult::RejectedInvalidKey;
    }
    if (TypeTag.Equals(TEXT("string"), ESearchCase::IgnoreCase) || TypeTag.Equals(TEXT("FString"), ESearchCase::IgnoreCase)) {
        bOutParseValid = true;
        return Registry.SetConfig<FString>(KeyName, CleanValue);
    }
    if (TypeTag.Equals(TEXT("name"), ESearchCase::IgnoreCase) || TypeTag.Equals(TEXT("FName"), ESearchCase::IgnoreCase)) {
        bOutParseValid = true;
        return Registry.SetConfig<FName>(KeyName, FName(*CleanValue));
    }
    if (TypeTag.Equals(TEXT("vector"), ESearchCase::IgnoreCase) || TypeTag.Equals(TEXT("FVector"), ESearchCase::IgnoreCase)) {
        FVector Parsed = FVector::ZeroVector;
        bOutParseValid = Parsed.InitFromString(CleanValue);
        return bOutParseValid ? Registry.SetConfig<FVector>(KeyName, Parsed) : ESetConfigResult::RejectedInvalidKey;
    }
    if (TypeTag.Equals(TEXT("rotator"), ESearchCase::IgnoreCase) || TypeTag.Equals(TEXT("FRotator"), ESearchCase::IgnoreCase)) {
        FRotator Parsed = FRotator::ZeroRotator;
        bOutParseValid = Parsed.InitFromString(CleanValue);
        return bOutParseValid ? Registry.SetConfig<FRotator>(KeyName, Parsed) : ESetConfigResult::RejectedInvalidKey;
    }
    if (TypeTag.Equals(TEXT("tag"), ESearchCase::IgnoreCase) || TypeTag.Equals(TEXT("FGameplayTag"), ESearchCase::IgnoreCase)) {
        const FGameplayTag Tag = UGameplayTagsManager::Get().RequestGameplayTag(FName(*CleanValue), false);
        bOutParseValid = Tag.IsValid();
        return bOutParseValid ? Registry.SetConfig<FGameplayTag>(KeyName, Tag) : ESetConfigResult::RejectedInvalidKey;
    }
    return ESetConfigResult::RejectedInvalidKey;
}

/**
 * @brief 拆解原始键规格（如 int32:MyKey）为可选类型标签与净配置键名
 * @param TrimmedSpec 已去空白的键规格
 * @param OutTypeTag 传出类型标签（无显式标签时为空）
 * @param OutKeyName 传出配置键名
 * @return 规格与键名均合法非空返回 true
 */
bool ParseKeySpec(const FString& TrimmedSpec, FString& OutTypeTag, FName& OutKeyName) {
    FString KeyText = TrimmedSpec;
    int32 ColonIndex = INDEX_NONE;
    if (TrimmedSpec.FindChar(TEXT(':'), ColonIndex)) {
        OutTypeTag = TrimmedSpec.Left(ColonIndex).TrimStartAndEnd();
        KeyText = TrimmedSpec.Mid(ColonIndex + 1).TrimStartAndEnd();
        if (OutTypeTag.IsEmpty()) {
            GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置桥接】拒绝空类型前缀的非法配置规格 [%s]。"), *TrimmedSpec);
            return false;
        }
    }
    if (KeyText.IsEmpty()) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置桥接】拒绝空配置键规格 [%s]。"), *TrimmedSpec);
        return false;
    }
    OutKeyName = FName(*KeyText);
    if (OutKeyName.IsNone()) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置桥接】拒绝保留空键名 [%s]。"), *TrimmedSpec);
        return false;
    }
    return true;
}

/**
 * @brief 向已解析目标注册表注入单条外部键值规格
 * @param Registry 目标配置注册表引用
 * @param RawKeySpec 原始键规格
 * @param RawValue 原始字符串值
 * @return 解析合法且成功写入返回 true
 */
bool ApplySingleEntryToRegistry(FConfigRegistry& Registry, const FString& RawKeySpec, const FString& RawValue) {
    const FString TrimmedSpec = RawKeySpec.TrimStartAndEnd();
    if (TrimmedSpec.IsEmpty()) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置桥接】拒绝空键规格外部配置输入。"));
        return false;
    }

    FString ExplicitTypeTag;
    FName KeyName;
    if (!ParseKeySpec(TrimmedSpec, ExplicitTypeTag, KeyName)) {
        return false;
    }
    if (Registry.IsReadOnly(KeyName)) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置桥接】拦截对只读配置键 [%s] 的外部覆盖请求。"), *KeyName.ToString());
        return false;
    }

    const FString CleanValue = StripMatchingQuotes(RawValue);
    FStringView EffectiveTypeTag = ExplicitTypeTag;
    if (EffectiveTypeTag.IsEmpty()) {
        if (const TOptional<FConfigRegistry::FConfigVariant> Existing = Registry.GetRawConfigOptional(KeyName)) {
            EffectiveTypeTag = Game::Config::GetVariantTypeName(*Existing);
        } else {
            EffectiveTypeTag = TEXT("string");
        }
    }

    bool bParseValid = false;
    const ESetConfigResult SetResult = TrySetTypedValue(Registry, KeyName, EffectiveTypeTag, CleanValue, bParseValid);
    if (!bParseValid) {
        GAMECORE_LOG(
            LogGameCoreConfig,
            Warning,
            TEXT("【配置桥接】外部配置值格式解析失败：键=[%s]，期望类型=[%.*s]，原始值=[%s]"),
            *KeyName.ToString(),
            EffectiveTypeTag.Len(),
            EffectiveTypeTag.GetData(),
            *RawValue
        );
        return false;
    }
    return SetResult == ESetConfigResult::Applied;
}

}  // namespace

/**
 * @brief 从指定 INI 配置文件的指定节读取全部键值对并注入 FConfigRegistry
 * @param ConfigFilename 目标 INI 文件名（如 GGameIni）
 * @param SectionName 目标节名称（如 TEXT("GameCore.Config")）
 * @param WorldContextObject 关联的世界上下文对象（为空表示全局根注册表）
 * @return 成功解析并写入的配置项数量
 */
int32 FConfigSourceBridge::LoadIniSection(const FString& ConfigFilename, const FString& SectionName, const UObject* WorldContextObject) {
    if (GConfig == nullptr || ConfigFilename.IsEmpty() || SectionName.IsEmpty()) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置桥接】加载 INI 节失败：参数无效或 GConfig 尚未初始化。"));
        return 0;
    }

    const FConfigSection* Section = GConfig->GetSection(*SectionName, false, ConfigFilename);
    if (Section == nullptr) {
        GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置桥接】INI 文件 [%s] 中未找到配置节 [%s]。"), *ConfigFilename, *SectionName);
        return 0;
    }

    const TSharedRef<FConfigRegistry> RegistryRef = FConfigRegistry::GetShared(WorldContextObject);
    FConfigRegistry& Registry = *RegistryRef;
    int32 AppliedCount = 0;
    for (const TPair<FName, FConfigValue>& Pair : *Section) {
        const FString KeyStr = Pair.Key.ToString();
        const FString TrimmedKey = KeyStr.TrimStartAndEnd();
        if (TrimmedKey.StartsWith(TEXT(";")) || TrimmedKey.StartsWith(TEXT("#")) || TrimmedKey.StartsWith(TEXT("//"))) {
            continue;
        }
        if (ApplySingleEntryToRegistry(Registry, KeyStr, Pair.Value.GetValue())) {
            ++AppliedCount;
        }
    }

    GAMECORE_LOG(
        LogGameCoreConfig,
        Verbose,
        TEXT("【配置桥接】从 INI 节 [%s] 成功注入 %d 项配置。"),
        *SectionName,
        AppliedCount
    );
    return AppliedCount;
}

/**
 * @brief 批量解析内存键值对映射并注入 FConfigRegistry
 * @param KeyValues 键值对集合（键支持可选前缀如 int32:MaxPlayers、float:Speed 等）
 * @param WorldContextObject 关联的世界上下文对象（为空表示全局根注册表）
 * @return 成功解析并写入的配置项数量
 */
int32 FConfigSourceBridge::ApplyKeyValueMap(const TMap<FString, FString>& KeyValues, const UObject* WorldContextObject) {
    const TSharedRef<FConfigRegistry> RegistryRef = FConfigRegistry::GetShared(WorldContextObject);
    FConfigRegistry& Registry = *RegistryRef;
    int32 AppliedCount = 0;
    for (const TPair<FString, FString>& Pair : KeyValues) {
        if (ApplySingleEntryToRegistry(Registry, Pair.Key, Pair.Value)) {
            ++AppliedCount;
        }
    }
    GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置桥接】批量键值对注入完成：共成功 %d / %d 项。"), AppliedCount, KeyValues.Num());
    return AppliedCount;
}

/**
 * @brief 解析命令行参数中带指定前缀的覆盖项（如 -Config.Combat.Crit=0.5）并注入 FConfigRegistry
 * @param CommandLine 原始命令行字符串
 * @param ArgPrefix 命令行参数匹配前缀（默认 TEXT("Config.")，自动兼容前导 - 与 --）
 * @param WorldContextObject 关联的世界上下文对象（为空表示全局根注册表）
 * @return 成功解析并写入的配置项数量
 */
int32 FConfigSourceBridge::ApplyCommandLineOverrides(const TCHAR* CommandLine, const FString& ArgPrefix, const UObject* WorldContextObject) {
    if (CommandLine == nullptr || ArgPrefix.IsEmpty()) {
        return 0;
    }

    FString NormalizedPrefix = ArgPrefix;
    if (NormalizedPrefix.StartsWith(TEXT("-"))) {
        NormalizedPrefix.RightChopInline(1);
        if (NormalizedPrefix.StartsWith(TEXT("-"))) {
            NormalizedPrefix.RightChopInline(1);
        }
    }
    if (NormalizedPrefix.IsEmpty()) {
        return 0;
    }

    const TSharedRef<FConfigRegistry> RegistryRef = FConfigRegistry::GetShared(WorldContextObject);
    FConfigRegistry& Registry = *RegistryRef;
    int32 AppliedCount = 0;
    const TArray<FString> Tokens = TokenizeQuoteAware(CommandLine);

    for (const FString& RawToken : Tokens) {
        const FString UnquotedToken = StripMatchingQuotes(RawToken);
        if (!UnquotedToken.StartsWith(TEXT("-"))) {
            continue;
        }

        FString Body = UnquotedToken.RightChop(1);
        if (Body.StartsWith(TEXT("-"))) {
            Body.RightChopInline(1);
        }
        if (!Body.StartsWith(NormalizedPrefix, ESearchCase::IgnoreCase)) {
            continue;
        }

        const FString Remainder = Body.RightChop(NormalizedPrefix.Len());
        FString KeySpec;
        FString RawValue;
        if (Remainder.Split(TEXT("="), &KeySpec, &RawValue)) {
            if (ApplySingleEntryToRegistry(Registry, KeySpec, RawValue)) {
                ++AppliedCount;
            }
        } else {
            GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置桥接】忽略缺少 '=' 分隔符的命令行配置参数 [%s]。"), *UnquotedToken);
        }
    }
    GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置桥接】命令行配置覆盖完成：共成功注入 %d 项。"), AppliedCount);
    return AppliedCount;
}

/**
 * @brief 解析单条外部键值规格并安全写入 FConfigRegistry（只读键与非法格式在边界直接拦截）
 * @param RawKeySpec 原始键规格（如 TEXT("Combat.Crit") 或 TEXT("float:Combat.Crit")）
 * @param RawValue 原始字符串值
 * @param WorldContextObject 关联的世界上下文对象（为空表示全局根注册表）
 * @return 解析合法且成功写入返回 true；只读拦截或格式非法返回 false
 */
bool FConfigSourceBridge::ApplySingleEntry(const FString& RawKeySpec, const FString& RawValue, const UObject* WorldContextObject) {
    const TSharedRef<FConfigRegistry> RegistryRef = FConfigRegistry::GetShared(WorldContextObject);
    return ApplySingleEntryToRegistry(*RegistryRef, RawKeySpec, RawValue);
}
