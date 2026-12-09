/**
 * @file FInputModeArbiter.cpp
 * @brief 纯 C++ 输入模式与光标多源仲裁器策略内核实现
 */

#include "Mode/FInputModeArbiter.h"

void FInputModeArbiter::SetBaseMode(const FGameInputModeState& InBaseState) {
    BaseState = InBaseState;
}

FInputModeHandle FInputModeArbiter::Acquire(const FGameInputModeDesc& Desc) {
    return ModeSlots.Emplace(FModeLeaseRecord{ NextSequence++, Desc });
}

bool FInputModeArbiter::Release(FInputModeHandle Handle) {
    return ModeSlots.Remove(Handle);
}

bool FInputModeArbiter::IsHandleActive(FInputModeHandle Handle) const noexcept {
    return ModeSlots.IsValidHandle(Handle);
}

FGameInputModeState FInputModeArbiter::Evaluate() const {
    if (ModeSlots.IsEmpty()) {
        return BaseState;
    }

    const FModeLeaseRecord* BestRecord = nullptr;
    for (const FModeLeaseRecord& Record : ModeSlots.GetDenseValues()) {
        if (BestRecord == nullptr
            || Record.Desc.Priority > BestRecord->Desc.Priority
            || (Record.Desc.Priority == BestRecord->Desc.Priority && Record.Sequence > BestRecord->Sequence)) {
            BestRecord = &Record;
        }
    }

    return BestRecord->Desc.State;
}

bool FInputModeArbiter::EvaluateIfChanged(FGameInputModeState& OutState) {
    FGameInputModeState Evaluated = Evaluate();
    if (bHasCommittedState && Evaluated == LastCommittedState) {
        return false;
    }

    LastCommittedState = Evaluated;
    bHasCommittedState = true;
    OutState = MoveTemp(Evaluated);
    return true;
}

void FInputModeArbiter::Reset() {
    ModeSlots.Reset();
    NextSequence = 1u;
    bHasCommittedState = false;
    LastCommittedState = FGameInputModeState();
}
