/**
 * @file FPseudoRandomDistribution.cpp
 * @brief FPseudoRandomDistribution 伪随机平滑分布器实现
 */

#include "Random/FPseudoRandomDistribution.h"

#include "Random/FGameRandomStream.h"

/**
 * @brief 按目标标称概率构造平滑分布器
 * @param InNominalProbability 标称概率（钳制到 [0.0f, 1.0f]）
 */
FPseudoRandomDistribution::FPseudoRandomDistribution(float InNominalProbability) noexcept {
    SetNominalProbability(InNominalProbability);
}

/**
 * @brief 更新标称概率并重算递增步长常数 C（保留当前已积累的连续失败次数）
 * @param InNominalProbability 新标称概率（钳制到 [0.0f, 1.0f]）
 */
void FPseudoRandomDistribution::SetNominalProbability(float InNominalProbability) noexcept {
    NominalProbability = FMath::IsFinite(InNominalProbability)
        ? FMath::Clamp(InNominalProbability, 0.0f, 1.0f)
        : 0.0f;
    PreciseIncrementConstant = CalculatePreciseConstantForProbability(static_cast<double>(NominalProbability));
    IncrementConstant = static_cast<float>(PreciseIncrementConstant);
    CachedNominalProbability = NominalProbability;
}

/**
 * @brief 预览下一次掷骰即将生效的瞬时成功概率（采用双精度步长常数避免高连败或低概率截断偏差）
 * @return 下一次判定概率 [0.0f, 1.0f]
 */
float FPseudoRandomDistribution::GetNextRollProbability() const noexcept {
    if (!FMath::IsFinite(NominalProbability) || NominalProbability <= 0.0f) {
        return 0.0f;
    }
    if (NominalProbability >= 1.0f) {
        return 1.0f;
    }
    const int32 ClampedStreak = FMath::Clamp(FailureStreak, 0, MaxFailureStreak);
    const int64 NextAttempt = static_cast<int64>(ClampedStreak) + 1LL;
    const double EffectiveConstant = EnsureConstantUpToDate();
    const double RawChance = EffectiveConstant * static_cast<double>(NextAttempt);
    return static_cast<float>(FMath::Clamp(RawChance, 0.0, 1.0));
}

/**
 * @brief 使用给定随机流执行一次平滑掷骰判定（内部全双精度计算并采用 RollChanceDouble 判定）
 * @param Stream 隔离随机数流
 * @return 命中返回 true（内部重置连续失败计数），未命中返回 false（递增连续失败计数）
 */
bool FPseudoRandomDistribution::Roll(FGameRandomStream& Stream) noexcept {
    if (!FMath::IsFinite(NominalProbability) || NominalProbability <= 0.0f) {
        return false;
    }
    if (NominalProbability >= 1.0f) {
        FailureStreak = 0;
        return true;
    }

    const double EffectiveConstant = EnsureConstantUpToDate();
    IncrementConstant = static_cast<float>(EffectiveConstant);
    const int32 ClampedStreak = FMath::Clamp(FailureStreak, 0, MaxFailureStreak);
    const double CurrentChance = FMath::Clamp(EffectiveConstant * static_cast<double>(static_cast<int64>(ClampedStreak) + 1LL), 0.0, 1.0);
    if (Stream.RollChanceDouble(CurrentChance)) {
        FailureStreak = 0;
        return true;
    }

    if (FailureStreak < MaxFailureStreak) {
        ++FailureStreak;
    }
    return false;
}

/**
 * @brief 当外部序列化或编辑器修改 NominalProbability 时自动刷新内部双精度常数缓存
 * @return 最新的有效双精度步长常数 C
 */
double FPseudoRandomDistribution::EnsureConstantUpToDate() const noexcept {
    const float SafeNominal = FMath::IsFinite(NominalProbability)
        ? FMath::Clamp(NominalProbability, 0.0f, 1.0f)
        : 0.0f;
    if (CachedNominalProbability != SafeNominal || (SafeNominal > 0.0f && PreciseIncrementConstant <= 0.0)) {
        PreciseIncrementConstant = CalculatePreciseConstantForProbability(static_cast<double>(SafeNominal));
        CachedNominalProbability = SafeNominal;
    }
    return PreciseIncrementConstant;
}

/**
 * @brief 通过双精度二分逼近求解给定标称概率对应的 PRD 步长常数 C（单精度接口）
 * @param Probability 标称概率 [0.0f, 1.0f]
 * @return 精确匹配的步长常数 C
 */
float FPseudoRandomDistribution::CalculateConstantForProbability(float Probability) noexcept {
    return static_cast<float>(CalculatePreciseConstantForProbability(static_cast<double>(Probability)));
}

/**
 * @brief 通过双精度二分逼近求解给定标称概率对应的全精度 PRD 步长常数 C
 * @param Probability 标称概率 [0.0, 1.0]
 * @return 双精度步长常数 C
 */
double FPseudoRandomDistribution::CalculatePreciseConstantForProbability(double Probability) noexcept {
    if (!FMath::IsFinite(Probability) || Probability <= 0.0) {
        return 0.0;
    }
    if (Probability >= 1.0) {
        return 1.0;
    }

    const double TargetP = Probability;
    double Low = 0.0;
    double High = TargetP;
    double Mid = TargetP;

    for (int32 Iteration = 0; Iteration < 60; ++Iteration) {
        Mid = 0.5 * (Low + High);
        const double EffectiveP = EvaluateEffectiveProbability(Mid);
        if (EffectiveP < TargetP) {
            Low = Mid;
        } else {
            High = Mid;
        }
        if ((High - Low) <= High * 1e-15) {
            break;
        }
    }

    return Mid;
}

/**
 * @brief 评估给定步长常数 C 下的理论宏观有效触发概率（极小常数走 O(1) 渐近展开，消除 int32 溢出与主线程卡顿）
 * @param ConstantC 步长常数 C
 * @return 理论有效触发概率
 */
double FPseudoRandomDistribution::EvaluateEffectiveProbability(double ConstantC) noexcept {
    if (!FMath::IsFinite(ConstantC) || ConstantC <= 0.0) {
        return 0.0;
    }
    if (ConstantC >= 1.0) {
        return 1.0;
    }
    if (ConstantC <= 1e-6) {
        const double HalfPiOverC = (UE_DOUBLE_PI * 0.5) / ConstantC;
        const double HalfPiTimesC = (UE_DOUBLE_PI * 0.5) * ConstantC;
        const double ExpectedTrials =
            FMath::Sqrt(HalfPiOverC) - (1.0 / 3.0) + (1.0 / 12.0) * FMath::Sqrt(HalfPiTimesC);
        return ExpectedTrials > 0.0 ? (1.0 / ExpectedTrials) : 0.0;
    }

    const int64 MaxAttempts = static_cast<int64>(FMath::CeilToDouble(1.0 / ConstantC));
    double ExpectedTrials = 0.0;
    double SurvivalProbability = 1.0;

    for (int64 Attempt = 1; Attempt <= MaxAttempts; ++Attempt) {
        const double StepProbability = FMath::Min(1.0, static_cast<double>(Attempt) * ConstantC);
        ExpectedTrials += static_cast<double>(Attempt) * StepProbability * SurvivalProbability;
        SurvivalProbability *= (1.0 - StepProbability);
        if (SurvivalProbability <= 1e-16) {
            break;
        }
    }

    return ExpectedTrials > 0.0 ? (1.0 / ExpectedTrials) : 0.0;
}
