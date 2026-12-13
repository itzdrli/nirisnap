import QtQuick
import qs.Common
import qs.DCommon.Widgets
import qs.Modules.Plugins

PluginSettings {
    id: root
    pluginId: "nirisnap"

    StyledText {
        width: parent.width
        text: "Nirisnap 截图与 OCR 设置"
        font.pixelSize: Theme.fontSizeLarge
        font.weight: Theme.fontWeightMedium
        color: Theme.surfaceText
    }

    SelectionSetting {
        settingKey: "defaultAction"
        label: "左键点击动作"
        description: "点击顶栏图标或控制中心卡片时的默认行为（右键打开完整菜单）"
        options: [
            { label: "区域框选截图（推荐）", value: "region" },
            { label: "区域 OCR 识字", value: "ocr" },
            { label: "打开截图菜单弹窗", value: "popout" },
            { label: "独立窗口截图", value: "window" },
            { label: "全屏截图", value: "fullscreen" }
        ]
        defaultValue: "region"
    }

    SelectionSetting {
        settingKey: "defaultOutput"
        label: "截图后行为"
        description: "框选完成后打开原地悬浮工具栏，或跳过编辑直接输出"
        options: [
            { label: "原地悬浮标注栏（回车/双击复制）", value: "editor" },
            { label: "松手立即复制到剪贴板", value: "copy" },
            { label: "松手立即保存到文件", value: "save" },
            { label: "松手立即复制并保存", value: "both" }
        ]
        defaultValue: "editor"
    }

    SliderSetting {
        settingKey: "closeDelayMs"
        label: "菜单收起等待延迟"
        description: "从弹窗或控制中心发起截图前等待面板动画隐藏的时间"
        defaultValue: 180
        minimum: 40
        maximum: 500
        unit: "ms"
        startIcon: "schedule"
    }
}
