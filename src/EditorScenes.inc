    // The project entry remains a portable .wbench file. Its companion manifest
    // addresses additional scene files by immutable IDs, independent of labels.
    Q_PROPERTY(QVariantList projectScenes READ projectScenes NOTIFY projectScenesChanged)
    Q_PROPERTY(QString activeSceneId READ activeSceneId NOTIFY projectScenesChanged)
    Q_PROPERTY(QString projectEntry READ projectEntry NOTIFY projectScenesChanged)
    QVariantList projectScenes() const;
    QString activeSceneId() const { return m_sceneBook.id; }
    QString projectEntry() const;
    Q_SIGNAL void projectScenesChanged();
    Q_SIGNAL void terrainWorkspaceRequested(QString id,bool source);
    Q_SIGNAL void createSceneRequested(QString folder);
    Q_INVOKABLE void requestNewScene(const QString &folder);
    Q_INVOKABLE bool createProjectScene(const QString &name, const QString &folder, int width, int depth,
                                        int seed, int baseHeight, int seaLevel, const QVariantMap &options);
    Q_INVOKABLE bool openProjectScene(const QString &id, bool saveFirst = false);
    Q_INVOKABLE bool editProjectScene(const QString &id, const QString &operation, const QString &value = {});
    Q_INVOKABLE QStringList projectAssetReferences(const QString &id) const;
    Q_INVOKABLE QString terrainAsset(const QString &id,const QString &operation,const QString &name={},
                                     bool includeEdits=true,bool bundle=true,bool confirm=false);
    Q_INVOKABLE bool duplicateForSelection(const QString &id, const QString &name);
    Q_INVOKABLE bool exportProjectScenes(const QUrl &parent, const QStringList &ids);

  private:
    struct SceneBook {
        QString root, id;
        QByteArray original;
        QHash<QString,QString> versions;
        QJsonObject index;
        QString entry() const;
        QString file(const QString &key) const;
        QJsonObject row(const QString &key) const;
        bool legacy() const { return !root.isEmpty() && !index.contains("sceneFormat"); }
        bool read(QString &path, const QString &requested, QString &error);
        bool unchanged(QString &error) const;
        bool lock(QLockFile &guard, QString &error) const;
        bool publish(QJsonObject next, QString &error);
        bool backup(QString &error) const;
    };
    SceneBook m_sceneBook;
    QVariantMap terrainLink(const wb::TerrainInstance &t) const;
    bool placeTerrainAsset(wb::TerrainInstance source,const wb::World &payload,int x,int z,const QJsonObject &row);
    static bool resolveSceneLinks(SceneBook &book, wb::World &world, QString &error);
    static QJsonObject sceneRecord(const wb::World &world, const QJsonObject &entries, QJsonObject row);
    static bool writeSceneBook(const QString &folder, const QString &file, const wb::World &world,
                               const QJsonObject &entries, const SceneBook *original, QString &error);
    bool validateSceneCommand() const;
    bool changeScene(const QString &id, const QString &action, const QString &value,
                     const QString &folder = {}, const wb::World *source = nullptr);
    bool protectProjectSave(const QString &path, QString &error) const;
    static bool verifySceneLinks(QJsonObject &record, const wb::World &world, const wb::SharedLibrary &content,
                                 const QHash<QString,QString> &versions, const QJsonObject &oldLinks, QString &error);
    bool prepareActiveScene(const wb::World &world, QJsonObject &next, QString &error);
    QString activeSceneName() const;
    bool sceneUse(const QSet<QString> &ids, QStringList *users, QString &reason) const;
  public:
