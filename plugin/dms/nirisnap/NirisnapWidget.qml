import QtQuick
import Quickshell
import Quickshell.Io
import qs.Common
import qs.Services
import qs.DCommon.Widgets
import qs.Modules.Plugins

PluginComponent {
    id: root

    layerNamespacePlugin: "nirisnap"
    property var popoutService: null

    property string defaultAction: pluginData.defaultAction || "region"
    property string defaultOutput: pluginData.defaultOutput || "editor"
    property int closeDelayMs: pluginData.closeDelayMs !== undefined ? pluginData.closeDelayMs : 180
    property string resolvedBinary: Paths.strip(Paths.home) + "/.local/bin/nirisnap"

    Process {
        id: probeLocalBin
        command: ["test", "-x", Paths.strip(Paths.home) + "/.local/bin/nirisnap"]
        onExited: exitCode => {
            root.resolvedBinary = (exitCode === 0)
                ? (Paths.strip(Paths.home) + "/.local/bin/nirisnap")
                : "nirisnap";
        }
    }

    Component.onCompleted: {
        probeLocalBin.running = true;
    }

    property var pendingArgs: []

    Timer {
        id: launchTimer
        interval: Math.max(0, root.closeDelayMs)
        repeat: false
        onTriggered: {
            if (root.pendingArgs.length > 0) {
                const cmd = [root.resolvedBinary].concat(root.pendingArgs);
                root.pendingArgs = [];
                Quickshell.execDetached(cmd);
            }
        }
    }

    function buildArgs(mode, outputOverride) {
        if (mode === "ocr")
            return ["--ocr"];
        if (mode === "clipboard")
            return ["--clipboard"];

        let args = [];
        if (mode === "window")
            args.push("--capture-window");
        else if (mode === "fullscreen")
            args.push("--capture-fullscreen");
        else
            args.push("--capture-region");

        const out = outputOverride || root.defaultOutput;
        if (out === "copy")
            args.push("--copy");
        else if (out === "save")
            args.push("--save");
        else if (out === "both") {
            args.push("--copy");
            args.push("--save");
        }
        return args;
    }

    function launchCapture(mode, withDelay) {
        root.pendingArgs = buildArgs(mode);
        if (withDelay) {
            launchTimer.interval = Math.max(40, root.closeDelayMs);
            launchTimer.restart();
        } else {
            const cmd = [root.resolvedBinary].concat(root.pendingArgs);
            root.pendingArgs = [];
            Quickshell.execDetached(cmd);
        }
    }

    // Left-click: immediate capture unless user chose "popout" menu
    pillClickAction: root.defaultAction === "popout" ? null : ((x, y, width, section, screen) => {
        root.launchCapture(root.defaultAction, false);
    })

    // Control Center tile
    ccWidgetIcon: "screenshot_region"
    ccWidgetPrimaryText: "截图 / OCR"
    ccWidgetSecondaryText: "框选 · 标注 · 识字"
    ccWidgetIsActive: false
    ccWidgetIsToggle: false

    onCcWidgetToggled: {
        if (popoutService && typeof popoutService.closeControlCenter === "function")
            popoutService.closeControlCenter();
        root.launchCapture(root.defaultAction === "popout" ? "region" : root.defaultAction, true);
    }

    horizontalBarPill: Component {
        Row {
            spacing: Theme.spacingXS
            DIcon {
                name: "screenshot_region"
                color: Theme.primary
                size: root.iconSize
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    verticalBarPill: Component {
        Column {
            spacing: Theme.spacingXS
            DIcon {
                name: "screenshot_region"
                color: Theme.primary
                size: root.iconSize
                anchors.horizontalCenter: parent.horizontalCenter
            }
        }
    }

    popoutContent: Component {
        PopoutComponent {
            id: popout

            headerText: "Nirisnap 截图"
            detailsText: "原地框选 · 双击或回车直接复制"

            property var actionsModel: [
                { icon: "screenshot_region", title: "区域框选截图", subtitle: "自动悬停窗口 · 悬浮标注栏", mode: "region" },
                { icon: "document_scanner", title: "区域 OCR 识字", subtitle: "框选松手即识别文字到剪贴板", mode: "ocr" },
                { icon: "web_asset", title: "独立窗口截图", subtitle: "使用 Niri 原生窗口渲染", mode: "window" },
                { icon: "fullscreen", title: "当前屏幕全屏", subtitle: "截取整个焦点显示器", mode: "fullscreen" },
                { icon: "content_paste", title: "编辑剪贴板图像", subtitle: "对已复制的图片打码标注", mode: "clipboard" }
            ]

            Column {
                width: parent.width
                spacing: Theme.spacingS

                Repeater {
                    model: popout.actionsModel

                    delegate: StyledRect {
                        width: parent.width
                        height: 52
                        radius: Theme.cornerRadius
                        color: rowArea.containsMouse ? Theme.chipSurface : Theme.cardSurface

                        Row {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.spacingM
                            anchors.rightMargin: Theme.spacingM
                            spacing: Theme.spacingM

                            DIcon {
                                name: modelData.icon
                                color: Theme.primary
                                size: 22
                                anchors.verticalCenter: parent.verticalCenter
                            }

                            Column {
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                StyledText {
                                    text: modelData.title
                                    color: Theme.surfaceText
                                    font.pixelSize: Theme.fontSizeMedium
                                    font.weight: Theme.fontWeightMedium
                                }

                                StyledText {
                                    text: modelData.subtitle
                                    color: Theme.surfaceVariantText
                                    font.pixelSize: Theme.fontSizeSmall
                                }
                            }
                        }

                        MouseArea {
                            id: rowArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                popout.closePopout();
                                root.launchCapture(modelData.mode, true);
                            }
                        }
                    }
                }
            }
        }
    }

    popoutWidth: 320
    popoutHeight: 380
}
