#ifndef CAMERASETTINGS_H
#define CAMERASETTINGS_H

#include <QMetaType>
#include <QSize>
#include <QString>

struct CameraSettings
{
    QSize resolution = QSize(160, 120); //尺寸
    bool verticalFlip = false; //垂直
    bool horizontalFlip = false; //水平

    int brightness = 0;//亮度
    int contrast = 0;//对比度
    int saturation = 0;//饱和度
    int jpegQuality = 15;//JPAG质量（0..63，15是固件侧的初始值）
    int wbMode = 0;//白平衡模式 0..4
    int specialEffect = 0;//特殊效果 0..6
    bool colorbar = false;//彩条测试

};

// 设置请求的最终结果。注意：这是“领域”概念，不含任何线上状态码
enum class SettingOutcome
{
    Applied,            //设备已应用，actual可信
    Rejected,           //设备明确拒绝：参数非法/应用失败，设备参数未变
    Busy,               //设备暂时不可更改
    Timeout,            //未收到应答，设备是都已应用未知
    NotSupported,       //当前链路不支持设置（HTTP源）
    TransportError      //写失败/链路断开，命令是否送达未知
};

struct SettingResult
{
    SettingOutcome outcome = SettingOutcome::TransportError;
    CameraSettings actual;  //仅Applied时为“设备确认值”
    QString reason;         //面向用户的中文描述

    bool applied() const
    {
        return outcome == SettingOutcome::Applied;
    }
    bool retryable() const
    {
        return outcome == SettingOutcome::Busy 
        || outcome == SettingOutcome::Timeout 
        || outcome == SettingOutcome::TransportError;
    }
    bool stateKnown() const
    {
        return outcome != SettingOutcome::Timeout && outcome != SettingOutcome::TransportError;
    }

    //只有“确定没生效”才允许把UI控件恢复成上次确认值
    bool needRollBack() const 
    {
        return stateKnown() && !applied();
    }
};

Q_DECLARE_METATYPE(CameraSettings)
Q_DECLARE_METATYPE(SettingResult)

#endif // CAMERASETTINGS_H

