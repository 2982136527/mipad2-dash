import QtQuick

Item {
    id: iconRoot
    property string iconName: ""
    property string itemName: ""
    property bool isDirectory: false
    property bool isApp: false
    property string basePath: "qrc:/latte/assets/icons/"

    readonly property string assetKey: resolveAsset(iconName, itemName, isDirectory, isApp)

    function resolveAsset(name, label, dir, app) {
        const k = (name || "").toLowerCase()
        const n = (label || "").toLowerCase()

        // 1. Direct custom asset keys
        const direct = [
            "app-launcher", "app-files", "app-terminal", "app-windows", "app-settings",
            "app-notifications", "app-browser", "app-editor", "app-media", "app-image", "app-generic",
            "folder-blue", "folder-home", "folder-desktop", "folder-documents", "folder-download",
            "folder-pictures", "folder-music", "folder-videos", "folder-trash",
            "file-text", "file-pdf", "file-code", "file-image", "file-video", "file-audio",
            "file-archive", "file-generic",
            "weather-clear", "weather-few-clouds", "weather-fog", "weather-showers",
            "weather-snow", "weather-storm"
        ]
        if (direct.indexOf(k) >= 0) return k

        // 2. Weather icons
        if (k.startsWith("weather-")) {
            if (k.includes("clear") || k.includes("sun")) return "weather-clear"
            if (k.includes("fog") || k.includes("mist")) return "weather-fog"
            if (k.includes("storm") || k.includes("thunder")) return "weather-storm"
            if (k.includes("snow")) return "weather-snow"
            if (k.includes("shower") || k.includes("rain")) return "weather-showers"
            return "weather-few-clouds"
        }

        // 3. Directories & File Manager sidebar shortcuts (distinct color-coded folders)
        if (dir || k === "folder" || k.startsWith("folder-") || k.startsWith("user-")) {
            if (k === "user-home" || n === "个人文件夹" || n === "主目录" || n === "home") return "folder-home"
            if (k === "user-desktop" || n === "桌面" || n === "desktop") return "folder-desktop"
            if (k === "folder-documents" || n === "文稿" || n === "文档" || n === "documents") return "folder-documents"
            if (k === "folder-download" || n === "下载" || n === "downloads") return "folder-download"
            if (k === "folder-pictures" || n === "图片" || n === "pictures" || n === "photos") return "folder-pictures"
            if (k === "folder-music" || n === "音乐" || n === "music") return "folder-music"
            if (k === "folder-videos" || n === "视频" || n === "videos" || n === "movies") return "folder-videos"
            if (k.includes("trash") || n === "废纸篓" || n === "回收站" || n === "trash") return "folder-trash"
            return "folder-blue"
        }

        // 4. Known desktop / dock applications
        if (k === "view-app-grid") return "app-launcher"
        if (k === "system-file-manager" || k === "latte-files" || k === "thunar" || k.includes("file-manager") || k.includes("nautilus")) return "app-files"
        if (k === "utilities-terminal" || k === "foot" || k.includes("terminal") || k.includes("konsole") || n.includes("终端")) return "app-terminal"
        if (k === "preferences-system-windows") return "app-windows"
        if (k === "preferences-system-notifications") return "app-notifications"
        if (k === "preferences-system" || k.startsWith("preferences-") || k.includes("settings") || n.includes("设置")) return "app-settings"

        if (app) {
            if (k.includes("firefox") || k.includes("chrom") || k.includes("browser") || k.includes("web") || k.includes("epiphany") || n.includes("浏览器")) return "app-browser"
            if (k.includes("editor") || k.includes("code") || k.includes("vim") || k.includes("kate") || k.includes("mousepad") || k.includes("gedit") || k.includes("writer") || n.includes("编辑")) return "app-editor"
            if (k.includes("music") || k.includes("audio") || k.includes("video") || k.includes("mpv") || k.includes("vlc") || k.includes("media") || k.includes("player") || n.includes("音乐") || n.includes("视频")) return "app-media"
            if (k.includes("image") || k.includes("photo") || k.includes("gimp") || k.includes("loupe") || k.includes("eog") || k.includes("ristretto") || n.includes("图片") || n.includes("相册")) return "app-image"
            return "app-generic"
        }

        // 5. Files (check MIME icon name & filename extension)
        if (k.includes("pdf") || n.endsWith(".pdf")) return "file-pdf"
        if (k.startsWith("video-") || /\.(mp4|mkv|webm|mov|avi|flv|m4v)$/.test(n)) return "file-video"
        if (k.startsWith("audio-") || /\.(mp3|flac|wav|ogg|m4a|aac|opus)$/.test(n)) return "file-audio"
        if (k.startsWith("image-") || /\.(png|jpe?g|webp|gif|svg|bmp|ico|heic)$/.test(n)) return "file-image"
        if (k.includes("archive") || k.includes("compressed") || k.includes("zip") || k.includes("tar") || /\.(zip|tar|gz|tgz|bz2|xz|7z|rar|deb|rpm)$/.test(n)) return "file-archive"
        if (k.includes("script") || k.includes("json") || k.includes("xml") || k.includes("html") || k.includes("javascript") || k.includes("python") || /\.(qml|cpp|hpp|c|h|py|js|ts|sh|bash|zsh|json|ya?ml|toml|css|html?|xml|rs|go|cmake)$/.test(n)) return "file-code"
        if (k.startsWith("text-") || k.includes("document") || k.includes("office") || /\.(txt|md|log|ini|conf|cfg|csv|docx?|odt|rtf)$/.test(n)) return "file-text"

        return "file-generic"
    }

    Image {
        anchors.fill: parent
        source: iconRoot.basePath + iconRoot.assetKey + ".png"
        fillMode: Image.PreserveAspectFit
        smooth: true
        mipmap: true
        asynchronous: false
        sourceSize: Qt.size(128, 128)
    }
}
