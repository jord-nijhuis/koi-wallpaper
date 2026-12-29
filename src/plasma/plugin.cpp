#include <QQmlExtensionPlugin>
#include <qqml.h>
#include "koi_wallpaper_item.h"

class KoiWallpaperPlugin : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)
public:
    void registerTypes(const char *uri) override {
        qmlRegisterType<KoiWallpaperItem>(uri, 1, 0, "KoiWallpaperItem");
    }
};
#include "plugin.moc"
