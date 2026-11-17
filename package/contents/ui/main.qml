import QtQuick
import io.github.phobosk.windows2tray 1.0

Item {
    ScriptConfig {
        id: config
        Component.onCompleted: prepareRuntime()
    }
    // Delay all window handling and shortcut registration until the legacy script is gone.
    Loader {
        active: config.ready
        sourceComponent: Component {
            WindowManager { scriptConfig: config }
        }
    }
}
