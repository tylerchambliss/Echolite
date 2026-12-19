#ifndef UPDATESSCREENGUI_H
#define UPDATESSCREENGUI_H

#include "DependencyInfo.h"
#include "EasyQProperties.h"

#include "VersionManager.h"
#include "Ffmpeg.h"
#include "Ytdlp.h"
#include "JsRuntime.h"

#include <thread>

#include <QObject>
#include <QMap>
#include <QMetaObject>
#include <QDesktopServices>
#include <QtQml/qqml.h>

class UpdatesScreenGUI : public QObject
{
    Q_OBJECT
    Q_PROPERTY(DependencyInfo* selectedDependency READ GetSelectedDependency NOTIFY SelectedDependencyChanged)
    Q_PROPERTY(QString platformInfo READ GetPlatformInfo CONSTANT)
    Q_PROPERTY(QString latestAppVersion READ GetLatestAppVersion NOTIFY LatestAppVersionChanged)
    SIMPLE_QPROPERTY(bool, allInstalled, AllInstalled, _allInstalled)
    SIMPLE_QPROPERTY(bool, anyUpdateAvailable, AnyUpdateAvailable, _anyUpdateAvailable)
    SIMPLE_QPROPERTY(bool, anyDependencyUpdateAvailable, AnyDependencyUpdateAvailable, _anyDependencyUpdateAvailable)

    public:
        explicit UpdatesScreenGUI(QObject* parent = 0);

        QString GetPlatformInfo() const;
        QString GetLatestAppVersion() const;

        Q_INVOKABLE void SelectDependency(const DependencyInfo::EDependency& dependency);

        Q_INVOKABLE DependencyInfo* GetDependency(const DependencyInfo::EDependency& dependency) const;
        Q_INVOKABLE DependencyInfo* GetSelectedDependency() const;
    public slots:
        void CheckForUpdatesButtonClicked();
        void SourceButtonClicked();
    private:
        DependencyInfo* CreateDependency(const DependencyInfo::EDependency& type, const QString& name, const QString& iconSource, const std::string& cacheSource, std::function<bool()> installedFunction, std::function<bool()> installedOnSystemFunction, std::function<std::string()> getVersionFunction, std::function<bool()> updateAvailableFunction, std::function<std::string(std::function<void(const std::string&)>)> updateFunction, std::function<std::string()> downloadFunction, std::function<QList<GUIReleaseInfo>(int, int)> getReleasesFunction);

        void CheckAllDependenciesInstalled();
        void CheckAllDependenciesUpToDate();
    private:
        DependencyInfo::EDependency _selectedDependencyType;

        QMap<DependencyInfo::EDependency, DependencyInfo*> _dependencies;
        
        bool _allInstalled = false;
        bool _anyUpdateAvailable = false;
        bool _anyDependencyUpdateAvailable = false;
    signals:
        void SelectedDependencyChanged();
        void LatestAppVersionChanged();
};

#endif