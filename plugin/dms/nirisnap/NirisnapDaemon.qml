import QtQuick
import Quickshell
import Quickshell.Io
import qs.Common
import qs.Modules.Plugins

PluginComponent {
    id: root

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

    function runArgs(args) {
        Quickshell.execDetached([root.resolvedBinary].concat(args));
        return "OK";
    }

    IpcHandler {
        target: "nirisnap"

        function region(): string {
            return root.runArgs(["--capture-region"]);
        }

        function ocr(): string {
            return root.runArgs(["--ocr"]);
        }

        function window(): string {
            return root.runArgs(["--capture-window"]);
        }

        function fullscreen(): string {
            return root.runArgs(["--capture-fullscreen"]);
        }

        function clipboard(): string {
            return root.runArgs(["--clipboard"]);
        }

        function quickCopy(): string {
            return root.runArgs(["--capture-region", "--copy"]);
        }
    }
}
