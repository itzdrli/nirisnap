import QtQuick
import qs.Common
import qs.DCommon.Widgets
import qs.Modules.Plugins

PluginSettings {
    id: root
    pluginId: "nirisnap"

    StyledText {
        width: parent.width
        text: "Nirisnap settings"
        font.pixelSize: Theme.fontSizeLarge
        font.weight: Theme.fontWeightMedium
        color: Theme.surfaceText
    }

    SelectionSetting {
        settingKey: "defaultAction"
        label: "Left-click action"
        description: "What clicking the bar icon or Control Center tile does (right-click opens the full menu)"
        options: [
            { label: "Capture region (recommended)", value: "region" },
            { label: "Copy text from region", value: "ocr" },
            { label: "Open the capture menu", value: "popout" },
            { label: "Capture window", value: "window" },
            { label: "Capture full screen", value: "fullscreen" }
        ]
        defaultValue: "region"
    }

    SelectionSetting {
        settingKey: "defaultOutput"
        label: "After selecting"
        description: "Open the toolbar next to the selection, or skip editing"
        options: [
            { label: "Show toolbar (Enter or double-click copies)", value: "editor" },
            { label: "Copy right away", value: "copy" },
            { label: "Save right away", value: "save" },
            { label: "Copy and save right away", value: "both" }
        ]
        defaultValue: "editor"
    }

    SliderSetting {
        settingKey: "closeDelayMs"
        label: "Panel close delay"
        description: "How long to wait for the popout or Control Center to close before capturing"
        defaultValue: 180
        minimum: 40
        maximum: 500
        unit: "ms"
        startIcon: "schedule"
    }
}
