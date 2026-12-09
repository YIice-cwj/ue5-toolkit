/**
 * @file InputDeviceTrackerTest.cpp
 * @brief FInputDeviceTracker 纯状态机死区、位移阈值与冷却防抖单元测试
 */

#include "Device/FInputDeviceTracker.h"

#if WITH_AUTOMATION_TESTS

#include <limits>

#include "Device/FGameInputPreprocessor.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputDeviceTrackerPolicyTest,
    "Game.Input.Device.TrackerPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证设备状态机的摇杆死区、鼠标累计位移阈值、冷却防抖与手柄家族继承语义
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputDeviceTrackerPolicyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FInputDeviceTrackerConfig Config;
    Config.AnalogDeadZone = 0.25f;
    Config.MouseMoveThresholdPx = 16.0f;
    Config.SwitchCooldownSeconds = 0.15;

    FInputDeviceTracker UnknownTracker(Config);
    FGameInputDeviceEvent ZeroDeltaMouse;
    ZeroDeltaMouse.EventType = EGameInputRawEventType::MouseMove;
    ZeroDeltaMouse.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    ZeroDeltaMouse.MouseDelta = FVector2D::ZeroVector;
    ZeroDeltaMouse.TimestampSeconds = 0.5;
    TestFalse(TEXT("Unknown 状态下零位移鼠标事件不触发切入键鼠"), UnknownTracker.ProcessEvent(ZeroDeltaMouse));
    TestEqual(TEXT("零位移后仍保持 Unknown"), UnknownTracker.GetActiveDeviceType(), EGameInputDeviceType::Unknown);

    FInputDeviceTracker Tracker(Config);
    TestEqual(TEXT("初始设备为 Unknown"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::Unknown);
    TestEqual(TEXT("初始手柄家族为 None"), Tracker.GetActiveGamepadFamily(), EGameGamepadFamily::None);

    FGameInputDeviceEvent InvalidEvent;
    InvalidEvent.SourceDevice = EGameInputDeviceType::Unknown;
    TestFalse(TEXT("Unknown 设备事件被忽略"), Tracker.ProcessEvent(InvalidEvent));
    InvalidEvent.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    InvalidEvent.TimestampSeconds = std::numeric_limits<double>::quiet_NaN();
    TestFalse(TEXT("NaN 时间戳事件被忽略"), Tracker.ProcessEvent(InvalidEvent));

    FInputDeviceTracker GenericPadTracker(Config);
    FGameInputDeviceEvent GenericFirstPad;
    GenericFirstPad.EventType = EGameInputRawEventType::KeyDown;
    GenericFirstPad.SourceDevice = EGameInputDeviceType::Gamepad;
    GenericFirstPad.SourceGamepadFamily = EGameGamepadFamily::None;
    GenericFirstPad.TimestampSeconds = 1.0;
    TestTrue(TEXT("Unknown 态无厂商手柄按键回落 Generic"), GenericPadTracker.ProcessEvent(GenericFirstPad));
    TestEqual(TEXT("无厂商手柄家族回落 Generic"), GenericPadTracker.GetActiveGamepadFamily(), EGameGamepadFamily::Generic);
    TestTrue(TEXT("ForceSetDevice(Gamepad, None) 规范为 Generic"), GenericPadTracker.ForceSetDevice(EGameInputDeviceType::Gamepad, EGameGamepadFamily::None, 2.0) == false);
    TestTrue(
        TEXT("ForceSetDevice 切为键鼠且 NaN 时间戳安全归零"),
        GenericPadTracker.ForceSetDevice(
            EGameInputDeviceType::KeyboardMouse,
            EGameGamepadFamily::Xbox,
            std::numeric_limits<double>::quiet_NaN(),
            TEXT("ForceKBM")
        )
    );
    TestEqual(TEXT("NaN ForceSetDevice 时间戳归零"), GenericPadTracker.GetLastSwitchTimeSeconds(), 0.0);
    TestEqual(TEXT("切为键鼠后手柄家族强制归 None"), GenericPadTracker.GetActiveGamepadFamily(), EGameGamepadFamily::None);

    FGameInputDeviceEvent KeyEvent;
    KeyEvent.EventType = EGameInputRawEventType::KeyDown;
    KeyEvent.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    KeyEvent.TimestampSeconds = 1.0;
    KeyEvent.ReasonName = TEXT("W");
    TestTrue(TEXT("首次键盘按下立即切换为 KeyboardMouse"), Tracker.ProcessEvent(KeyEvent));
    TestEqual(TEXT("当前设备应为 KeyboardMouse"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::KeyboardMouse);

    FGameInputDeviceEvent DriftAnalog;
    DriftAnalog.EventType = EGameInputRawEventType::AnalogAxis;
    DriftAnalog.SourceDevice = EGameInputDeviceType::Gamepad;
    DriftAnalog.SourceGamepadFamily = EGameGamepadFamily::Xbox;
    DriftAnalog.AnalogAbsValue = std::numeric_limits<float>::quiet_NaN();
    DriftAnalog.TimestampSeconds = 1.9;
    TestFalse(TEXT("NaN 摇杆轴值被安全忽略"), Tracker.ProcessEvent(DriftAnalog));
    DriftAnalog.AnalogAbsValue = 0.20f;
    DriftAnalog.TimestampSeconds = 2.0;
    TestFalse(TEXT("低于死区 0.25 的摇杆漂移不触发切换"), Tracker.ProcessEvent(DriftAnalog));
    TestEqual(TEXT("设备仍保持 KeyboardMouse"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::KeyboardMouse);

    FGameInputDeviceEvent RedundantMouseMove;
    RedundantMouseMove.EventType = EGameInputRawEventType::MouseMove;
    RedundantMouseMove.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    RedundantMouseMove.MouseDelta = FVector2D(30.0, 0.0);
    RedundantMouseMove.TimestampSeconds = 2.01;
    TestFalse(TEXT("已在键鼠态下收到 MouseMove 直接短路返回 false"), Tracker.ProcessEvent(RedundantMouseMove));

    FGameInputDeviceEvent ValidAnalog = DriftAnalog;
    ValidAnalog.AnalogAbsValue = 0.40f;
    ValidAnalog.TimestampSeconds = 2.05;
    TestTrue(TEXT("超过死区与冷却时间后切换为 Xbox 手柄"), Tracker.ProcessEvent(ValidAnalog));
    TestEqual(TEXT("当前设备为 Gamepad"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::Gamepad);
    TestEqual(TEXT("当前手柄家族为 Xbox"), Tracker.GetActiveGamepadFamily(), EGameGamepadFamily::Xbox);

    FGameInputDeviceEvent RapidMouseClick;
    RapidMouseClick.EventType = EGameInputRawEventType::MouseButton;
    RapidMouseClick.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    RapidMouseClick.TimestampSeconds = 2.10;
    TestFalse(TEXT("处于 0.15s 冷却窗口内的点击不触发频繁回切"), Tracker.ProcessEvent(RapidMouseClick));

    FGameInputDeviceEvent SmallMouseMove;
    SmallMouseMove.EventType = EGameInputRawEventType::MouseMove;
    SmallMouseMove.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    SmallMouseMove.MouseDelta = FVector2D(6.0, 0.0);
    SmallMouseMove.TimestampSeconds = 3.0;
    TestFalse(TEXT("累计鼠标位移 6px < 16px 不触发回切"), Tracker.ProcessEvent(SmallMouseMove));

    SmallMouseMove.MouseDelta = FVector2D(6.0, 0.0);
    SmallMouseMove.TimestampSeconds = 3.05;
    TestFalse(TEXT("累计鼠标位移 12px < 16px 仍不触发回切"), Tracker.ProcessEvent(SmallMouseMove));

    SmallMouseMove.MouseDelta = FVector2D(5.0, 0.0);
    SmallMouseMove.TimestampSeconds = 3.10;
    TestTrue(TEXT("累计鼠标位移 17px >= 16px 且超过冷却后切回 KeyboardMouse"), Tracker.ProcessEvent(SmallMouseMove));
    TestEqual(TEXT("切回键鼠后手柄家族重置为 None"), Tracker.GetActiveGamepadFamily(), EGameGamepadFamily::None);

    FGameInputDeviceEvent PsButton;
    PsButton.EventType = EGameInputRawEventType::KeyDown;
    PsButton.SourceDevice = EGameInputDeviceType::Gamepad;
    PsButton.SourceGamepadFamily = EGameGamepadFamily::PlayStation;
    PsButton.TimestampSeconds = 4.0;
    TestTrue(TEXT("切换为 PlayStation 手柄"), Tracker.ProcessEvent(PsButton));

    FGameInputDeviceEvent GenericButton;
    TestTrue(
        TEXT("标准手柄按钮 ClassifyKeyDown 分类成功"),
        FGameInputPreprocessor::ClassifyKeyDown(EKeys::Gamepad_FaceButton_Bottom, 4.15, GenericButton)
    );
    TestEqual(
        TEXT("未标明厂商的标准按钮返回 None 以便继承"),
        FGameInputPreprocessor::ResolveGamepadFamily(EKeys::Gamepad_FaceButton_Bottom),
        EGameGamepadFamily::None
    );
    TestFalse(TEXT("标准按钮事件继承已有 PlayStation 家族，不引发覆盖误切换"), Tracker.ProcessEvent(GenericButton));
    TestEqual(TEXT("家族仍保持 PlayStation"), Tracker.GetActiveGamepadFamily(), EGameGamepadFamily::PlayStation);

    TestTrue(
        TEXT("ForceSetDevice 直接注入 Switch 生效"),
        Tracker.ForceSetDevice(EGameInputDeviceType::Gamepad, EGameGamepadFamily::Switch, 5.0, TEXT("CommonUI"))
    );
    TestFalse(
        TEXT("注入相同状态不重复触发"),
        Tracker.ForceSetDevice(EGameInputDeviceType::Gamepad, EGameGamepadFamily::Switch, 5.1, TEXT("CommonUI"))
    );
    TestFalse(TEXT("ForceSetDevice 拒绝 Unknown"), Tracker.ForceSetDevice(EGameInputDeviceType::Unknown));
    TestEqual(TEXT("GetLastSwitchReason 返回 CommonUI"), Tracker.GetLastSwitchReason(), FName(TEXT("CommonUI")));
    TestEqual(TEXT("GetLastSwitchTimeSeconds 返回 5.0"), Tracker.GetLastSwitchTimeSeconds(), 5.0);

    FGameInputDeviceEvent DecayedMove;
    DecayedMove.EventType = EGameInputRawEventType::MouseMove;
    DecayedMove.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    DecayedMove.MouseDelta = FVector2D(10.0, 0.0);
    DecayedMove.TimestampSeconds = 6.0;
    TestFalse(TEXT("衰减前首次 10px 移动未达阈值"), Tracker.ProcessEvent(DecayedMove));
    DecayedMove.TimestampSeconds = 6.65;
    TestFalse(TEXT("超过 0.5s 衰减窗口后旧 10px 位移已清零，新 10px 不触发切回"), Tracker.ProcessEvent(DecayedMove));

    FGameInputDeviceEvent CooldownOverMove = DecayedMove;
    CooldownOverMove.MouseDelta = FVector2D(20.0, 0.0);
    CooldownOverMove.TimestampSeconds = 7.0;
    TestTrue(TEXT("恢复键鼠后再做冷却测试"), Tracker.ProcessEvent(CooldownOverMove));

    FGameInputDeviceEvent DecayTestGamepad;
    DecayTestGamepad.EventType = EGameInputRawEventType::KeyDown;
    DecayTestGamepad.SourceDevice = EGameInputDeviceType::Gamepad;
    DecayTestGamepad.SourceGamepadFamily = EGameGamepadFamily::Xbox;
    DecayTestGamepad.TimestampSeconds = 7.50;
    TestTrue(TEXT("切入手柄并进入 0.15s 冷却期"), Tracker.ProcessEvent(DecayTestGamepad));

    CooldownOverMove.MouseDelta = FVector2D(20.0, 0.0);
    CooldownOverMove.TimestampSeconds = 7.55;
    TestFalse(TEXT("冷却期内超阈值鼠标位移暂被拦截但保留累计位移"), Tracker.ProcessEvent(CooldownOverMove));
    CooldownOverMove.MouseDelta = FVector2D(1.0, 0.0);
    CooldownOverMove.TimestampSeconds = 7.70;
    TestTrue(TEXT("冷却期满后微小后续移动立即利用保留累计位移切回键鼠"), Tracker.ProcessEvent(CooldownOverMove));

    DecayTestGamepad.TimestampSeconds = 8.00;
    TestTrue(TEXT("再次切入手柄以验证有效摇杆输入清空残留鼠标位移"), Tracker.ProcessEvent(DecayTestGamepad));
    FGameInputDeviceEvent PartialMouseNudge = DecayedMove;
    PartialMouseNudge.MouseDelta = FVector2D(10.0, 0.0);
    PartialMouseNudge.TimestampSeconds = 8.20;
    TestFalse(TEXT("手柄模式下轻微误碰鼠标 10px 暂不切回"), Tracker.ProcessEvent(PartialMouseNudge));

    FGameInputDeviceEvent ActiveStickMove;
    ActiveStickMove.EventType = EGameInputRawEventType::AnalogAxis;
    ActiveStickMove.SourceDevice = EGameInputDeviceType::Gamepad;
    ActiveStickMove.SourceGamepadFamily = EGameGamepadFamily::None;
    ActiveStickMove.AnalogAbsValue = 0.8f;
    ActiveStickMove.TimestampSeconds = 8.25;
    TestFalse(TEXT("有效摇杆输入继承手柄家族且清空先前 10px 鼠标累计位移"), Tracker.ProcessEvent(ActiveStickMove));

    PartialMouseNudge.MouseDelta = FVector2D(6.0, 0.0);
    PartialMouseNudge.TimestampSeconds = 8.30;
    TestFalse(TEXT("残留累计已被有效摇杆清零，后续 6px 不误切回键鼠"), Tracker.ProcessEvent(PartialMouseNudge));
    TestEqual(TEXT("仍稳定保持 Gamepad"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::Gamepad);

    FGameInputDeviceEvent NanMouse = SmallMouseMove;
    NanMouse.MouseDelta = FVector2D(std::numeric_limits<double>::quiet_NaN(), 0.0);
    TestFalse(TEXT("NaN X 鼠标增量被安全忽略"), Tracker.ProcessEvent(NanMouse));
    NanMouse.MouseDelta = FVector2D(0.0, std::numeric_limits<double>::quiet_NaN());
    TestFalse(TEXT("NaN Y 鼠标增量被安全忽略"), Tracker.ProcessEvent(NanMouse));

    FGameInputDeviceEvent ClassifiedEvent;
    TestFalse(TEXT("无效 FKey 分类返回 false"), FGameInputPreprocessor::ClassifyKeyDown(FKey(), 1.0, ClassifiedEvent));
    TestTrue(TEXT("键盘 KeyDown 分类正确"), FGameInputPreprocessor::ClassifyKeyDown(EKeys::W, 1.0, ClassifiedEvent));
    TestEqual(TEXT("W 识别为 KeyboardMouse"), ClassifiedEvent.SourceDevice, EGameInputDeviceType::KeyboardMouse);
    TestTrue(TEXT("触控 KeyDown 分类正确"), FGameInputPreprocessor::ClassifyKeyDown(EKeys::TouchKeys[0], 1.0, ClassifiedEvent));
    TestEqual(TEXT("触控键识别为 Touch"), ClassifiedEvent.SourceDevice, EGameInputDeviceType::Touch);
    TestTrue(TEXT("手柄 KeyDown 分类正确"), FGameInputPreprocessor::ClassifyKeyDown(EKeys::Gamepad_FaceButton_Bottom, 1.0, ClassifiedEvent));
    TestEqual(TEXT("手柄识别为 Gamepad"), ClassifiedEvent.SourceDevice, EGameInputDeviceType::Gamepad);
    TestFalse(TEXT("非手柄键 ClassifyAnalog 返回 false"), FGameInputPreprocessor::ClassifyAnalog(EKeys::W, 1.0f, 1.0, ClassifiedEvent));
    TestTrue(TEXT("手柄摇杆 ClassifyAnalog 返回 true"), FGameInputPreprocessor::ClassifyAnalog(EKeys::Gamepad_LeftX, -0.7f, 1.0, ClassifiedEvent));
    TestEqual(TEXT("AnalogAbsValue 取绝对值"), ClassifiedEvent.AnalogAbsValue, 0.7f);
    TestEqual(
        TEXT("鼠标移动 ClassifyPointerMove 识别为 KeyboardMouse"),
        FGameInputPreprocessor::ClassifyPointerMove(FVector2D(10.0, 0.0), false, 1.0).SourceDevice,
        EGameInputDeviceType::KeyboardMouse
    );
    TestEqual(
        TEXT("触控移动 ClassifyPointerMove 识别为 Touch"),
        FGameInputPreprocessor::ClassifyPointerMove(FVector2D(10.0, 0.0), true, 1.0).SourceDevice,
        EGameInputDeviceType::Touch
    );
    TestEqual(
        TEXT("鼠标按下 ClassifyPointerDown 识别为 KeyboardMouse"),
        FGameInputPreprocessor::ClassifyPointerDown(EKeys::LeftMouseButton, false, 1.0).SourceDevice,
        EGameInputDeviceType::KeyboardMouse
    );
    TestEqual(
        TEXT("触控按下 ClassifyPointerDown 识别为 Touch"),
        FGameInputPreprocessor::ClassifyPointerDown(EKeys::TouchKeys[0], true, 1.0).SourceDevice,
        EGameInputDeviceType::Touch
    );
    TestEqual(
        TEXT("滚轮 ClassifyMouseWheel 识别为 KeyboardMouse"),
        FGameInputPreprocessor::ClassifyMouseWheel(1.0).ReasonName,
        FName(TEXT("MouseWheel"))
    );
    TestEqual(
        TEXT("PS5 手柄家族识别"),
        FGameInputPreprocessor::ResolveGamepadFamily(FKey(TEXT("PS5_Cross"))),
        EGameGamepadFamily::PlayStation
    );
    TestEqual(
        TEXT("Switch 手柄家族识别"),
        FGameInputPreprocessor::ResolveGamepadFamily(FKey(TEXT("Switch_ProController_A"))),
        EGameGamepadFamily::Switch
    );
    TestEqual(
        TEXT("Xbox 手柄家族识别"),
        FGameInputPreprocessor::ResolveGamepadFamily(FKey(TEXT("Xbox_Menu"))),
        EGameGamepadFamily::Xbox
    );

    TestEqual(
        TEXT("NAME_None 手柄标识返回 None"),
        FGameInputPreprocessor::ResolveGamepadFamilyFromName(NAME_None),
        EGameGamepadFamily::None
    );
    TestEqual(
        TEXT("标准 Gamepad_LeftX 返回 None"),
        FGameInputPreprocessor::ResolveGamepadFamilyFromName(FName(TEXT("Gamepad_LeftX"))),
        EGameGamepadFamily::None
    );
    TestEqual(
        TEXT("硬件标识 Gamepad_PS5 不被 Gamepad_ 误杀，识别为 PlayStation"),
        FGameInputPreprocessor::ResolveGamepadFamilyFromName(FName(TEXT("Gamepad_PS5"))),
        EGameGamepadFamily::PlayStation
    );
    TestEqual(
        TEXT("硬件标识 Gamepad_Xbox 不被 Gamepad_ 误杀，识别为 Xbox"),
        FGameInputPreprocessor::ResolveGamepadFamilyFromName(FName(TEXT("Gamepad_Xbox"))),
        EGameGamepadFamily::Xbox
    );
    TestEqual(
        TEXT("硬件标识 Gamepad_Switch 识别为 Switch"),
        FGameInputPreprocessor::ResolveGamepadFamilyFromName(FName(TEXT("Gamepad_Switch"))),
        EGameGamepadFamily::Switch
    );
    TestEqual(
        TEXT("未知厂商标识符返回 None"),
        FGameInputPreprocessor::ResolveGamepadFamilyFromName(FName(TEXT("UnknownHardwareDevice"))),
        EGameGamepadFamily::None
    );

    FInputDeviceTrackerConfig BadConfig;
    BadConfig.AnalogDeadZone = std::numeric_limits<float>::quiet_NaN();
    BadConfig.MouseMoveThresholdPx = std::numeric_limits<float>::quiet_NaN();
    BadConfig.MouseAccumulationDecaySeconds = std::numeric_limits<double>::quiet_NaN();
    BadConfig.SwitchCooldownSeconds = std::numeric_limits<double>::quiet_NaN();
    Tracker.SetConfig(BadConfig);
    TestEqual(TEXT("非法死区回落默认 0.25"), Tracker.GetConfig().AnalogDeadZone, 0.25f);
    TestEqual(TEXT("非法位移阈值回落默认 16"), Tracker.GetConfig().MouseMoveThresholdPx, 16.0f);
    TestEqual(TEXT("非法衰减窗口回落默认 0.5"), Tracker.GetConfig().MouseAccumulationDecaySeconds, 0.5);
    TestEqual(TEXT("非法冷却时间回落默认 0.15"), Tracker.GetConfig().SwitchCooldownSeconds, 0.15);

    BadConfig.AnalogDeadZone = -0.5f;
    BadConfig.MouseMoveThresholdPx = -5.0f;
    BadConfig.MouseAccumulationDecaySeconds = 0.0;
    BadConfig.SwitchCooldownSeconds = -1.0;
    Tracker.SetConfig(BadConfig);
    TestEqual(TEXT("负位移阈值钳位为 0"), Tracker.GetConfig().MouseMoveThresholdPx, 0.0f);
    TestEqual(TEXT("零衰减窗口保留 0"), Tracker.GetConfig().MouseAccumulationDecaySeconds, 0.0);
    TestEqual(TEXT("负冷却时间钳位为 0"), Tracker.GetConfig().SwitchCooldownSeconds, 0.0);

    FGameInputDeviceEvent ZeroDecayMove = SmallMouseMove;
    ZeroDecayMove.MouseDelta = FVector2D(10.0, 0.0);
    ZeroDecayMove.TimestampSeconds = 20.0;
    TestTrue(TEXT("衰减窗口与位移阈值为 0 时立即切回键鼠"), Tracker.ProcessEvent(ZeroDecayMove));

    Tracker.Reset();
    TestEqual(TEXT("Reset 后回到 Unknown"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::Unknown);
    return true;
}

#endif
