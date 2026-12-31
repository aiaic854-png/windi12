// Windi desktop: one floating taskbar at the bottom, everything in the middle.
var panel = new Panel
panel.location = "bottom"
panel.height = 48
panel.floating = true
panel.opacity = "translucent"

var board = panel.addWidget("org.windi.widgets")     // weather, this PC, photos and notes
board.globalShortcut = "Meta+W"

panel.addWidget("org.kde.plasma.panelspacer")
panel.addWidget("org.windi.start")

var tasks = panel.addWidget("org.kde.plasma.icontasks")
tasks.currentConfigGroup = ["General"]
var pins = ["applications:org.kde.dolphin.desktop"]
if (applicationExists("firefox")) pins.push("applications:firefox.desktop")
else pins.push("applications:org.kde.falkon.desktop")
pins.push("applications:org.kde.discover.desktop", "applications:systemsettings.desktop")
tasks.writeConfig("launchers", pins)
tasks.writeConfig("iconSpacing", 0)
tasks.writeConfig("middleClickAction", "NewInstance")

panel.addWidget("org.kde.plasma.panelspacer")

// Wi-Fi, Bluetooth, sound, brightness and battery live in Quick Settings, so the
// tray doesn't load a second copy of each
var tray = panel.addWidget("org.kde.plasma.systemtray")
// newer Plasma keeps the settings on the tray itself, older ones on a container inside it
var inner = desktopById(tray.readConfig("SystrayContainmentId")) || tray
var keep = ["org.kde.plasma.clipboard", "org.kde.plasma.devicenotifier", "org.kde.plasma.notifications",
            "org.kde.plasma.cameraindicator", "org.kde.plasma.keyboardlayout",
            "org.kde.plasma.keyboardindicator", "org.kde.plasma.manage-inputmethod", "org.kde.plasma.printmanager"]
var moved = ["org.kde.plasma.networkmanagement", "org.kde.plasma.bluetooth", "org.kde.plasma.volume",
             "org.kde.plasma.brightness", "org.kde.plasma.mediacontroller", "org.kde.plasma.battery", "org.kde.kscreen",
             "org.kde.kdeconnect"]   // Phone Link adds itself once a phone is paired
inner.currentConfigGroup = ["General"]
inner.writeConfig("extraItems", keep)
inner.writeConfig("knownItems", keep.concat(moved))
// it still draws the pop-ups, but the list of notifications opens from the clock
inner.writeConfig("hiddenItems", ["org.kde.plasma.notifications"])
inner.reloadConfig()

var quick = panel.addWidget("org.windi.quicksettings")
quick.globalShortcut = "Meta+A"

panel.addWidget("org.windi.clock")     // time, calendar and notifications

panel.addWidget("org.windi.showdesktop")

var all = desktopsForActivity(currentActivity())
for (var i = 0; i < all.length; i++) {
    var d = all[i]
    d.wallpaperPlugin = "org.kde.image"
    d.currentConfigGroup = ["Wallpaper", "org.kde.image", "General"]
    d.writeConfig("Image", "file:///usr/share/wallpapers/WindiSilk/")
    d.currentConfigGroup = ["General"]
    d.writeConfig("arrangement", 1)      // icons run down the left side
    d.writeConfig("iconSize", 3)
    d.writeConfig("sortMode", -1)
}
