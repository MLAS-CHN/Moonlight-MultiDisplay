#include "appmodel.h"

#include <QSettings>
#include <utility>

AppModel::AppModel(QObject *parent)
    : QAbstractListModel(parent)
{
    connect(&m_BoxArtManager, &BoxArtManager::boxArtLoadComplete,
            this, &AppModel::handleBoxArtLoaded);
}

void AppModel::initialize(ComputerManager* computerManager, QString computerUuid, bool showHiddenGames)
{
    m_ComputerManager = computerManager;
    m_Computer.clear();
    m_CurrentGameId = 0;
    m_ShowHiddenGames = showHiddenGames;
    connect(m_ComputerManager, &ComputerManager::computerStateChanged,
            this, &AppModel::handleComputerStateChanged);

    const QVector<QSharedPointer<NvComputer>> computers = m_ComputerManager->getComputers();
    for (const QSharedPointer<NvComputer>& computer : computers) {
        if (computer->uuid == computerUuid) {
            m_Computer = computer;
            break;
        }
    }

    Q_ASSERT(!m_Computer.isNull());
    if (m_Computer.isNull()) {
        return;
    }

    QVector<NvApp> appList;
    {
        QReadLocker lock(&m_Computer->lock);
        m_CurrentGameId = m_Computer->currentGameId;
        appList = m_Computer->appList;
    }

    updateAppList(appList);
}

int AppModel::getRunningAppId()
{
    return m_CurrentGameId;
}

QString AppModel::getRunningAppName()
{
    if (m_CurrentGameId != 0) {
        for (int i = 0; i < m_AllApps.count(); i++) {
            if (m_AllApps[i].id == m_CurrentGameId) {
                return m_AllApps[i].name;
            }
        }
    }

    return nullptr;
}

QVariantList AppModel::availableMonitors() const
{
    QReadLocker lock(&m_Computer->lock);
    const auto& monitors = m_Computer->monitors;
    QVariantList devices;
    for (int i = 0; i < monitors.count; i++) {
        if (monitors.isAvailable(i)) {
            devices.append(i);
        }
    }
    return devices;
}

bool AppModel::hasMultipleMonitors() const
{
    QReadLocker lock(&m_Computer->lock);
    return m_Computer->monitors.version == 1 && m_Computer->monitors.count > 1;
}

QString AppModel::displaySettingsKey() const
{
    QReadLocker lock(&m_Computer->lock);
    return QStringLiteral("displaySettings/") + QString::fromLatin1(m_Computer->uuid.toUtf8().toHex());
}

QVariantMap AppModel::displaySettings() const
{
    QSettings settings;
    settings.beginGroup(displaySettingsKey());
    QVariantMap result;
    for (int i = 0; i < LI_MAX_VIDEO_STREAMS; i++) {
        const auto key = QString::number(i);
        NvDisplayRequest display(i);
        if (settings.contains(key) && display.load(settings.value(key).toMap())) {
            result.insert(key, display.settings());
        }
    }
    return result;
}

Session* AppModel::createSessionForApp(int appId, const QVariantList& devices, const QVariantMap& settings)
{
    if (devices.isEmpty() || devices.size() > LI_MAX_VIDEO_STREAMS) {
        return nullptr;
    }
    QVector<NvDisplayRequest> selection;
    for (const auto& device : devices) {
        bool ok;
        int id = device.toInt(&ok);
        NvDisplayRequest display(id);
        if (!ok || !display.load(settings.value(QString::number(id)).toMap())) {
            return nullptr;
        }
        selection.append(display);
    }
    {
        QReadLocker lock(&m_Computer->lock);
        if (!m_Computer->monitors.acceptsSelection(selection)) {
            return nullptr;
        }
    }
    for (const NvApp& candidate : std::as_const(m_AllApps)) {
        if (candidate.id == appId) {
            QSettings saved;
            saved.beginGroup(displaySettingsKey());
            for (const auto& display : std::as_const(selection)) {
                const auto key = QString::number(display.id);
                if (!settings.contains(key)) {
                    continue;
                }
                if (display.width || display.height || display.fps || display.bitrateKbps || !display.localDisplay.isEmpty()) {
                    saved.setValue(key, display.settings());
                }
                else {
                    saved.remove(key);
                }
            }
            NvApp app = candidate;
            return new Session(m_Computer, app, nullptr, selection);
        }
    }

    return nullptr;
}

int AppModel::getDirectLaunchAppIndex()
{
    for (int i = 0; i < m_VisibleApps.count(); i++) {
        if (m_VisibleApps[i].directLaunch) {
            return i;
        }
    }

    return -1;
}

int AppModel::rowCount(const QModelIndex &parent) const
{
    // For list models only the root node (an invalid parent) should return the list's size. For all
    // other (valid) parents, rowCount() should return 0 so that it does not become a tree model.
    if (parent.isValid())
        return 0;

    return m_VisibleApps.count();
}

QVariant AppModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return QVariant();

    Q_ASSERT(index.row() >= 0 && index.row() < m_VisibleApps.count());
    NvApp app = m_VisibleApps.at(index.row());

    switch (role)
    {
    case NameRole:
        return app.name;
    case RunningRole:
        return m_CurrentGameId == app.id;
    case BoxArtRole:
        // FIXME: const-correctness
        return const_cast<BoxArtManager&>(m_BoxArtManager).loadBoxArt(m_Computer, app);
    case HiddenRole:
        return app.hidden;
    case AppIdRole:
        return app.id;
    case DirectLaunchRole:
        return app.directLaunch;
    case AppCollectorGameRole:
        return app.isAppCollectorGame;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> AppModel::roleNames() const
{
    QHash<int, QByteArray> names;

    names[NameRole] = "name";
    names[RunningRole] = "running";
    names[BoxArtRole] = "boxart";
    names[HiddenRole] = "hidden";
    names[AppIdRole] = "appid";
    names[DirectLaunchRole] = "directLaunch";
    names[AppCollectorGameRole] = "appCollectorGame";

    return names;
}

void AppModel::quitRunningApp()
{
    m_ComputerManager->quitRunningApp(m_Computer);
}

bool AppModel::isAppCurrentlyVisible(const NvApp& app)
{
    for (const NvApp& visibleApp : std::as_const(m_VisibleApps)) {
        if (app.id == visibleApp.id) {
            return true;
        }
    }

    return false;
}

QVector<NvApp> AppModel::getVisibleApps(const QVector<NvApp>& appList)
{
    QVector<NvApp> visibleApps;

    for (const NvApp& app : appList) {
        // Don't immediately hide games that were previously visible. This
        // allows users to easily uncheck the "Hide App" checkbox if they
        // check it by mistake.
        if (m_ShowHiddenGames || !app.hidden || isAppCurrentlyVisible(app)) {
            visibleApps.append(app);
        }
    }

    return visibleApps;
}

void AppModel::updateAppList(QVector<NvApp> newList)
{
    m_AllApps = newList;

    QVector<NvApp> newVisibleList = getVisibleApps(newList);

    // Process removals and updates first, keeping remaining entries in the
    // relative order of newVisibleList so the insertion pass reproduces its
    // exact ordering (including name ties).
    int lastNewIndex = -1;
    for (int i = 0; i < m_VisibleApps.count(); i++) {
        const NvApp& existingApp = m_VisibleApps.at(i);

        bool found = false;
        for (int j = lastNewIndex + 1; j < newVisibleList.count(); j++) {
            const NvApp& newApp = newVisibleList.at(j);
            if (existingApp.id == newApp.id) {
                // If the sort key changed, remove it here and let the insertion
                // pass re-insert it at its new sorted position.
                if (existingApp.name.toLower() != newApp.name.toLower()) {
                    break;
                }

                // If the data changed, update it in our list
                if (existingApp != newApp) {
                    m_VisibleApps.replace(i, newApp);
                    emit dataChanged(createIndex(i, 0), createIndex(i, 0));
                }

                lastNewIndex = j;
                found = true;
                break;
            }
        }

        if (!found) {
            beginRemoveRows(QModelIndex(), i, i);
            m_VisibleApps.removeAt(i);
            endRemoveRows();
            i--;
        }
    }

    // Process additions now
    for (int i = 0; i < newVisibleList.count(); i++) {
        const NvApp& newApp = newVisibleList.at(i);
        if (i >= m_VisibleApps.count() || m_VisibleApps.at(i) != newApp) {
            beginInsertRows(QModelIndex(), i, i);
            m_VisibleApps.insert(i, newApp);
            endInsertRows();
        }
    }

    Q_ASSERT(newVisibleList == m_VisibleApps);
}

void AppModel::setAppHidden(int appIndex, bool hidden)
{
    Q_ASSERT(appIndex >= 0 && appIndex < m_VisibleApps.count());
    int appId = m_VisibleApps.at(appIndex).id;

    {
        QWriteLocker lock(&m_Computer->lock);

        for (NvApp& app : m_Computer->appList) {
            if (app.id == appId) {
                app.hidden = hidden;
                break;
            }
        }
    }

    m_ComputerManager->clientSideAttributeUpdated(m_Computer);
}

void AppModel::setAppDirectLaunch(int appIndex, bool directLaunch)
{
    Q_ASSERT(appIndex >= 0 && appIndex < m_VisibleApps.count());
    int appId = m_VisibleApps.at(appIndex).id;

    {
        QWriteLocker lock(&m_Computer->lock);

        for (NvApp& app : m_Computer->appList) {
            if (directLaunch) {
                // We must clear direct launch from all other apps
                // to set it on the new app.
                app.directLaunch = app.id == appId;
            }
            else if (app.id == appId) {
                // If we're clearing direct launch, we're done once we
                // find our matching app ID.
                app.directLaunch = false;
                break;
            }
        }
    }

    m_ComputerManager->clientSideAttributeUpdated(m_Computer);
}

void AppModel::handleComputerStateChanged(QSharedPointer<NvComputer> computer)
{
    // Ignore updates for computers that aren't ours
    if (computer != m_Computer) {
        return;
    }

    NvComputer::ComputerState state;
    NvComputer::PairState pairState;
    QVector<NvApp> appList;
    int currentGameId;
    {
        QReadLocker lock(&m_Computer->lock);
        state = m_Computer->state;
        pairState = m_Computer->pairState;
        appList = m_Computer->appList;
        currentGameId = m_Computer->currentGameId;
    }

    // If the computer has gone offline or we've been unpaired,
    // signal the UI so we can go back to the PC view.
    if (state == NvComputer::CS_OFFLINE ||
            pairState == NvComputer::PS_NOT_PAIRED) {
        emit computerLost();
        return;
    }

    // First, process additions/removals from the app list. This
    // is required because the new game may now be running, so
    // we can't check that first.
    if (appList != m_AllApps) {
        updateAppList(appList);
    }

    // Finally, process changes to the active app
    if (currentGameId != m_CurrentGameId) {
        int oldGameId = m_CurrentGameId;
        m_CurrentGameId = currentGameId;

        // First, invalidate the running state of newly running game
        for (int i = 0; i < m_VisibleApps.count(); i++) {
            if (m_VisibleApps[i].id == m_CurrentGameId) {
                emit dataChanged(createIndex(i, 0),
                                 createIndex(i, 0),
                                 QVector<int>() << RunningRole);
                break;
            }
        }

        // Next, invalidate the running state of the old game (if it exists)
        if (oldGameId != 0) {
            for (int i = 0; i < m_VisibleApps.count(); i++) {
                if (m_VisibleApps[i].id == oldGameId) {
                    emit dataChanged(createIndex(i, 0),
                                     createIndex(i, 0),
                                     QVector<int>() << RunningRole);
                    break;
                }
            }
        }
    }
}

void AppModel::handleBoxArtLoaded(QSharedPointer<NvComputer> computer, NvApp app, QUrl /* image */)
{
    Q_ASSERT(computer == m_Computer);

    int index = -1;
    for (int i = 0; i < m_VisibleApps.count(); i++) {
        if (m_VisibleApps.at(i).id == app.id) {
            index = i;
            break;
        }
    }

    // Make sure we're not delivering a callback to an app that's already been removed
    if (index >= 0) {
        // Let our view know the box art data has changed for this app
        emit dataChanged(createIndex(index, 0),
                         createIndex(index, 0),
                         QVector<int>() << BoxArtRole);
    }
    else {
        qWarning() << "App not found for box art callback:" << app.name;
    }
}
