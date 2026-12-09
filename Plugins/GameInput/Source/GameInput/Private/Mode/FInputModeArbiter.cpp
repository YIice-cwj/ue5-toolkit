/**
 * @file FInputModeArbiter.cpp
 * @brief 纯 C++ 输入模式与光标多源仲裁器策略内核实现
 */

#include "Mode/FInputModeArbiter.h"

void FInputModeArbiter::SetBaseMode(const FGameInputModeState& InBaseState) {
    BaseState = InBaseState;
}

FInputModeHandle FInputModeArbiter::Acquire(const FGameInputModeDesc& Desc) {
    uint32 SlotIndex = 0u;
    if (FreeIndices.Num() > 0) {
        SlotIndex = FreeIndices.Pop(EAllowShrinking::No);
    } else {
        SlotIndex = static_cast<uint32>(Slots.AddDefaulted());
    }

    FModeSlot& Slot = Slots[static_cast<int32>(SlotIndex)];
    Slot.bActive = true;
    Slot.Sequence = NextSequence++;
    Slot.Desc = Desc;
    ++ActiveLeaseCount;
    return FInputModeHandle(SlotIndex, Slot.Generation);
}

bool FInputModeArbiter::Release(FInputModeHandle Handle) {
    if (!Handle.IsValid()) {
        return false;
    }

    const uint32 SlotIndex = Handle.GetIndex();
    if (SlotIndex >= static_cast<uint32>(Slots.Num())) {
        return false;
    }

    FModeSlot& Slot = Slots[static_cast<int32>(SlotIndex)];
    if (!Slot.bActive || Slot.Generation != Handle.GetGeneration()) {
        return false;
    }

    Slot.bActive = false;
    Slot.Desc = FGameInputModeDesc();
    ++Slot.Generation;
    if (Slot.Generation == 0u) {
        Slot.Generation = 1u;
    }
    FreeIndices.Add(SlotIndex);
    --ActiveLeaseCount;
    return true;
}

bool FInputModeArbiter::IsHandleActive(FInputModeHandle Handle) const noexcept {
    if (!Handle.IsValid()) {
        return false;
    }

    const uint32 SlotIndex = Handle.GetIndex();
    if (SlotIndex >= static_cast<uint32>(Slots.Num())) {
        return false;
    }

    const FModeSlot& Slot = Slots[static_cast<int32>(SlotIndex)];
    return Slot.bActive && Slot.Generation == Handle.GetGeneration();
}

FGameInputModeState FInputModeArbiter::Evaluate() const {
    if (ActiveLeaseCount <= 0) {
        return BaseState;
    }

    const FModeSlot* BestSlot = nullptr;
    for (const FModeSlot& Slot : Slots) {
        if (!Slot.bActive) {
            continue;
        }
        if (BestSlot == nullptr
            || Slot.Desc.Priority > BestSlot->Desc.Priority
            || (Slot.Desc.Priority == BestSlot->Desc.Priority && Slot.Sequence > BestSlot->Sequence)) {
            BestSlot = &Slot;
        }
    }

    return BestSlot != nullptr ? BestSlot->Desc.State : BaseState;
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
    Slots.Reset();
    FreeIndices.Reset();
    ActiveLeaseCount = 0;
    NextSequence = 1u;
    bHasCommittedState = false;
    LastCommittedState = FGameInputModeState();
}
