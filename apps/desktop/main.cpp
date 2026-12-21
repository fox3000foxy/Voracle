#include <QtWidgets>
#include <QPainter>
#include <QProcess>
#include <QTranslator>
#include "audio-recovery.hpp"
#include "locale.hpp"
#include "tray.hpp"
#include "voice-packs.hpp"
#include "startup-timing.hpp"
#include "single-instance.hpp"
#ifdef VORACLE_AUDIO
#include "live.hpp"
#include "device-enumeration.hpp"
#include <QThread>
#ifdef _WIN32
#include <QDebug>
#endif
class AudioWorker : public QThread {
 Q_OBJECT
 public: QString models,source,sink; int speaker=0,basePitch=0,buffer=350; LiveSettings live; std::atomic<bool> stopping{false}; EnvironmentControls environment; QString environmentId;
 // Explicit stop (button, device switch, quit): cancels any pending
 // recovery wait and the capture loop's intent, then wakes the wait.
 void stop(){{QMutexLocker locker(&waitMutex_);stopping.store(true);}waitCondition_.wakeAll();}
 // Hotplug hint from the UI thread: the selected device may be back.
 // Generation-counted so a hint arriving while streaming (not waiting)
 // cannot shortcut the next backoff wait.
 void notifyDeviceAvailable(){{QMutexLocker locker(&waitMutex_);deviceEvents_.fetch_add(1);}waitCondition_.wakeAll();}
 signals: void message(QString);
 // (recovery::State, next delay in ms, consecutive failures)
 signals: void captureStateChanged(int,int,int);
 // Session stage from liveAudio: 0 = opening audio devices, 1 = loading models.
 signals: void stageChanged(int);
 protected:
 void run() override {
  using namespace voracle::recovery;
  CaptureController controller;
  controller.setSelectedDevice(source.toStdString());
  controller.startRequested();
  auto emitState=[&]{emit captureStateChanged(static_cast<int>(controller.state()),controller.nextDelayMs(),controller.attempts());};
  // Presence of the selected device by id (description accepted on
  // Windows). An empty id is the system default, always present.
  auto devicePresent=[&](const QString &id,bool isInput){
   if(id.isEmpty())return true;
#ifdef _WIN32
   // Native MMDevice presence (windows-mmdevice.hpp): same ids/labels Qt
   // reports, without loading Qt's multimedia backend just to re-check.
   // Runs on this worker thread; the check happens only at (re)start, not
   // per frame, and a miss parks in WaitingDevice below.
   return voracle::devices::nativeDevicePresent(id,isInput);
#else
   QProcess proc;proc.start(QStringLiteral("pactl"),{QStringLiteral("list"),QStringLiteral("short"),isInput?QStringLiteral("sources"):QStringLiteral("sinks")});
   if(!proc.waitForFinished(1000))return false;
   for(const auto &line:QString::fromUtf8(proc.readAllStandardOutput()).split('\n')){
    const auto fields=line.split('\t');
    if(fields.size()>1&&fields[1]==id)return true;
   }
   return false;
#endif
  };
  emitState();
  while(!stopping.load()){
   if(!devicePresent(source,true)||!devicePresent(sink,false)){
    // Selected device absent: park without consuming the retry budget
    // until it returns (hotplug hint) or the user stops. Each previous
    // liveAudio() call has fully unwound, so no duplicate streams.
    controller.failed(Failure::DeviceMissing);
    emitState();
    if(controller.state()==State::Failed||controller.state()==State::Stopped)break;
    if(!waitForRetry(controller.nextDelayMs())&&stopping.load())break;
    continue;
   }
   if(controller.state()==State::WaitingDevice){controller.deviceAvailable(source.toStdString());emitState();}
   controller.attemptStarted();
   try{
    bool streamUp=false;
    liveAudio(models.toStdString(),speaker,basePitch,live,buffer,source.toStdString(),sink.toStdString(),stopping,environment,[this,&controller,&streamUp,&emitState](double r,double a,double b,double loop,long cap,long out,long resyncs){
     if(!streamUp){streamUp=true;controller.started();emitState();}
     // loop = wall-clock seconds for the last 100 frames (incl. device
     // waits); cap/out = peak capture/output backlog ms; resyncs kept
     // cumulative so background stalls stay visible after they pass.
     emit message(tr("RTF %1 | Loop %2s | Cap %3ms | Out %4ms | Resync %5 | In %6 | Out %7").arg(r,0,'f',2).arg(loop,0,'f',2).arg(cap).arg(out).arg(resyncs).arg(a,0,'f',1).arg(b,0,'f',1));
    },[this](int stage){emit stageChanged(stage);});
    break;  // clean exit only happens on explicit stop
   }catch(const AudioDeviceError &e){
    if(stopping.load())break;
    controller.failed(Failure::DeviceError);
    if(controller.state()==State::Failed)emit message(QString::fromUtf8(e.what()));
    emitState();
    if(controller.state()==State::Failed)break;
    if(!waitForRetry(controller.nextDelayMs())&&stopping.load())break;
   }catch(const std::exception &e){
    if(stopping.load())break;
    controller.failed(Failure::Fatal);
    emitState();
    emit message(QString::fromUtf8(e.what()));  // raw cause wins over guidance
    break;
   }
  }
  if(stopping.load())controller.stopRequested();
 }
 private:
 // Interruptible backoff wait on the worker thread: sleeps until the
 // delay elapses, an explicit stop, or a device-available hint.
 // Returns false when woken early.
 bool waitForRetry(int ms){
  const int seen=deviceEvents_.load();
  QMutexLocker locker(&waitMutex_);
  if(stopping.load()||deviceEvents_.load()!=seen)return false;
  waitCondition_.wait(&waitMutex_,ms);
  return !stopping.load()&&deviceEvents_.load()==seen;
 }
 QMutex waitMutex_;
 QWaitCondition waitCondition_;
 std::atomic<int> deviceEvents_{0};
};
// Runs device enumeration off the GUI thread (see device-enumeration.hpp).
// The GUI-side RefreshController coalesces requests, so at most one
// enumeration is ever outstanding. An executor QObject is moved onto a
// dedicated QThread running exec(): enumerationFinished is queued back to
// the window, all widget work stays on the GUI thread. Queued invocation
// must target the executor (whose affinity is the worker thread); invoking
// on the QThread object itself would dispatch to the GUI thread that
// created it.
//
// Windows: enumeration and hotplug are native MMDevice (see
// windows-mmdevice.hpp). The executor owns this thread's MTA COM apartment,
// the IMMDeviceEnumerator and the IMMNotificationClient; callbacks arrive
// on RPC threads and are delivered to the window queued, with a QPointer
// guard, so no callback can touch the window after destruction. Teardown
// (deleteLater after thread finish) unregisters the callback before
// CoUninitialize (QTBUG-120198): the client is disabled, unregistered and
// released while the apartment is still up, then the apartment is closed.
class DeviceEnumerationExecutor : public QObject {
 Q_OBJECT
 public:
 std::atomic<bool> stopping_{false};
 std::atomic<quint64> queuedGeneration_{0};
 DeviceEnumerationExecutor(){qRegisterMetaType<voracle::devices::Enumeration>("voracle::devices::Enumeration");}
 ~DeviceEnumerationExecutor() override {
#ifdef _WIN32
  shutdownNative();
#endif
 }
 // Runs on the worker thread (queued before the first enumeration).
 void init(QObject *hotplugContext,std::function<void()> onChanged){
#ifdef _WIN32
  com_.initialize();
  if(!com_.usable()){
   qWarning()<<"Voracle: device worker CoInitializeEx failed:"<<voracle::devices::win::formatHResult(com_.result());
   return;
  }
  const HRESULT hr=voracle::devices::win::createEnumerator(enumerator_);
  if(FAILED(hr)){
   qWarning()<<"Voracle: device worker MMDeviceEnumerator failed:"<<voracle::devices::win::formatHResult(hr);
   return;
  }
  // The constructor leaves the refcount at 1; ComPtr adopts that reference
  // and COM adds its own while registered.
  notification_client_.reset(new voracle::devices::win::MMDeviceNotificationClient(hotplugContext,onChanged));
  const HRESULT regHr=enumerator_->RegisterEndpointNotificationCallback(notification_client_.get());
  if(FAILED(regHr)){
   qWarning()<<"Voracle: RegisterEndpointNotificationCallback failed:"<<voracle::devices::win::formatHResult(regHr);
   notification_client_.reset();
   enumerator_.reset();
  }
#else
  (void)hotplugContext;(void)onChanged;
#endif
 }
 void doEnumerate(){
  if(stopping_.load())return;
  const quint64 generation=queuedGeneration_.load();
  auto result=voracle::devices::enumerateDevices(&stopping_);
  if(stopping_.load())return;
  emit enumerationFinished(generation,result);
 }
 signals: void enumerationFinished(quint64 generation,voracle::devices::Enumeration result);
 private:
#ifdef _WIN32
 void shutdownNative() noexcept {
  // Runs in the destructor on the worker thread (deleteLater after finish).
  // Order matters: stop callbacks, unregister, release, then uninitialize.
  if(notification_client_)notification_client_->setEnabled(false);
  if(enumerator_&&notification_client_)
   enumerator_->UnregisterEndpointNotificationCallback(notification_client_.get());
  notification_client_.reset();
  enumerator_.reset();
  com_.shutdown();
 }
 voracle::devices::win::ScopedComInitializer com_;
 voracle::devices::win::ComPtr<IMMDeviceEnumerator> enumerator_;
 voracle::devices::win::ComPtr<voracle::devices::win::MMDeviceNotificationClient> notification_client_;
#endif
};
#endif

class Toggle : public QCheckBox {
public:
    using QCheckBox::QCheckBox;
    QSize sizeHint() const override { return {48,28}; }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen); p.setBrush(QColor(isChecked()?"#285b59":"#46525b"));
        p.drawRoundedRect(0,0,48,28,14,14);
        p.setBrush(QColor(isChecked()?"#00c9b0":"#c3cbd0"));
        p.drawEllipse(isChecked()?24:4,4,20,20);
        if(hasFocus()){p.setPen(QColor("#00c9b0"));p.setBrush(Qt::NoBrush);p.drawRoundedRect(1,1,46,26,13,13);}
    }
    bool hitButton(const QPoint &p) const override { return rect().contains(p); }
};
class Mic : public QWidget {
public:
    Mic(){setFixedSize(40,40);}
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.scale(1.6,1.6);
        p.setPen(QPen(QColor("#00c9b0"),1.5,Qt::SolidLine,Qt::RoundCap));
        p.drawRoundedRect(QRectF(9,2,6,13),3,3);
        p.drawArc(QRectF(5,4,14,14),180*16,180*16);
        p.drawLine(12,18,12,22);p.drawLine(8,22,16,22);
    }
};
class Window : public QWidget {
#ifdef VORACLE_AUDIO
    AudioWorker *worker=nullptr;
    QComboBox *input=new QComboBox,*output=new QComboBox;
    QPushButton *startButton=nullptr;
#ifndef _WIN32
    QTimer *deviceTimer=nullptr;
#endif
    QThread *deviceThread=nullptr;
    DeviceEnumerationExecutor *deviceExecutor=nullptr;
    voracle::devices::RefreshController deviceRefresh_;
    QList<voracle::devices::Entry> inputEntries_,outputEntries_;
    bool devicesLoaded_=false;  // first enumeration applied; Start gating is live
#endif
    QSystemTrayIcon *tray=nullptr;
    bool trayAvailable=false;
    bool quitting=false;
    int captureState=0;  // voracle::recovery::State of the worker, mirrors UI enablement
    QString envRoot=QDir(QCoreApplication::applicationDirPath()).filePath("environmental");
    QJsonObject envProfiles;
    QString packsRoot=voracle::packs::defaultPacksRoot();
    voracle::packs::Catalog catalog;
    QSettings prefs{"Voracle","Desktop"};
    QStackedWidget *pages = new QStackedWidget;
    QLabel *status = new QLabel(tr("Audio engine not connected"));
    QVBoxLayout* page(QVBoxLayout** footer=nullptr) {
        auto *w=new QWidget; auto *l=new QVBoxLayout(w);
        l->setContentsMargins(12,10,12,10);l->setSpacing(6);
        auto *outer=new QWidget;auto *layout=new QVBoxLayout(outer);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
        auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);scroll->setWidget(w);layout->addWidget(scroll,1);
        if(footer){*footer=new QVBoxLayout;(*footer)->setContentsMargins(12,6,12,10);layout->addLayout(*footer);}
        pages->addWidget(outer);return l;
    }
    QLabel* label(const QString &s,const char *role=nullptr) {
        auto *w=new QLabel(s); if(role)w->setObjectName(role);return w;
    }
    void section(QVBoxLayout *l,const QString &s){l->addWidget(label(s,"section"));}
    QVBoxLayout* panel(QVBoxLayout *l) {
        auto *w=new QFrame;w->setObjectName("panel");auto *v=new QVBoxLayout(w);
        v->setContentsMargins(9,8,9,8);l->addWidget(w);return v;
    }
    void range(QVBoxLayout *l,const QString &name,const QString &key,int min,int max,int def,const QString &unit,int step=1){
        auto *caption=label("","muted");auto *s=new QSlider(Qt::Horizontal);
        s->setAccessibleName(name.isEmpty()?key:name);s->setRange(min,max);s->setSingleStep(step);s->setPageStep(step);
        s->setValue(prefs.value(key,def).toInt());
        auto update=[=,this](int v){caption->setText((name.isEmpty()?QString():name+": ")+QString::number(v)+unit);prefs.setValue(key,v);pushLive();};
        connect(s,&QSlider::valueChanged,this,update);update(s->value());l->addWidget(caption);l->addWidget(s);
    }
    void noise(QVBoxLayout *l,const QString &name,const QString &key,bool def,int strength){
        auto *r=new QHBoxLayout;r->addWidget(label(name));r->addStretch();
        auto *t=new Toggle;t->setAccessibleName(name);t->setFixedSize(48,28);t->setChecked(prefs.value(key,def).toBool());
        connect(t,&QCheckBox::toggled,this,[=,this](bool v){prefs.setValue(key,v);t->update();pushLive();});
        r->addWidget(t);l->addLayout(r);range(l,"",key+"Strength",0,100,strength,"%",10);
    }
    // Copies persisted UI settings into the worker's hot atomics. Called on
    // every control change; relaxed stores only, safe while streaming.
    void pushLive(){
#ifdef VORACLE_AUDIO
        if(worker)applyPrefsToLive(worker->live);
#endif
    }
#ifdef VORACLE_AUDIO
    void applyPrefsToLive(LiveSettings &live){
        live.addedPitch=prefs.value("beatricePitch",0).toInt();
        live.inputGain=prefs.value("inputGain",100).toFloat()/100.f;
        live.outputGain=prefs.value("volume",80).toFloat()/100.f;
        live.preEnabled=prefs.value("rnnoise",false).toBool();
        live.preStrength=prefs.value("rnnoiseStrength",100).toFloat()/100.f;
        live.postEnabled=prefs.value("rnnoisePost",true).toBool();
        live.postStrength=prefs.value("rnnoisePostStrength",70).toFloat()/100.f;
        live.enhance=prefs.value("sourceEnhance",true).toBool();
        live.outputAgc=prefs.value("outputAgc",true).toBool();
        live.breathEnabled=prefs.value("breathGate",false).toBool();
        live.breathAttenuationDb=prefs.value("breathAttenuation",16).toFloat();
    }
    void updateEnvironment(){
        if(!worker)return;
        QString k="env_"+worker->environmentId+"_";
        auto &e=worker->environment;
        e.volume=prefs.value(k+"ambience",100).toInt();e.gain=prefs.value(k+"voice",0).toInt();
        e.intensity=prefs.value(k+"intensity",100).toInt();e.hp=prefs.value(k+"hp",20).toInt();e.lp=prefs.value(k+"lp",12000).toInt();
    }
    // Start is enabled only when the capture worker is not running (then it
    // acts as Stop) and both combos hold a present, enabled selection from a
    // completed enumeration. Validity is computed live so picking a valid
    // device after an unavailable one re-enables Start immediately.
    void updateStartEnabled(){
        if(!startButton)return;
        if(worker){startButton->setEnabled(true);return;}
        startButton->setEnabled(devicesLoaded_&&voracle::devices::selectionPresent(inputEntries_,input->currentIndex())&&voracle::devices::selectionPresent(outputEntries_,output->currentIndex()));
    }
    // Applies an enumeration result on the GUI thread (see
    // device-enumeration.hpp): rebuilds both combos preserving the selection
    // by id, refreshes Start/combo enablement, and wakes a parked recovery
    // wait when the selected device is present again. A previously selected
    // but absent device stays as a disabled "unavailable" entry with its id;
    // it is never silently replaced by another device, and the combos stay
    // editable so the user can pick a different device.
    void applyDevices(const voracle::devices::Enumeration &result){
        using namespace voracle::devices;
        QList<Entry> inputs=result.inputs,outputs=result.outputs;
#ifndef _WIN32
        inputs.prepend({QByteArray(),tr("Default"),true});
        outputs.prepend({QByteArray(),tr("Default"),true});
#endif
        auto fill=[](QComboBox *combo,const QList<Entry> &entries,const QByteArray &previousId,bool havePrevious,const QByteArray &defaultId,const QString &missing){
            const Restore restore=restoreSelection(entries,previousId,havePrevious,defaultId);
            const QSignalBlocker block(combo);
            combo->clear();
            for(const auto &e:entries)combo->addItem(e.label,e.id);
            if(restore.appendUnavailable){
                combo->addItem(missing,previousId);
                if(auto *model=qobject_cast<QStandardItemModel*>(combo->model()))
                    if(auto *item=model->item(combo->count()-1))item->setEnabled(false);
            }
            if(combo->count()>0)combo->setCurrentIndex(qBound(0,restore.index,combo->count()-1));
        };
        fill(input,inputs,input->currentData().toByteArray(),input->currentIndex()>=0,result.defaultInput,tr("Microphone unavailable"));
        fill(output,outputs,output->currentData().toByteArray(),output->currentIndex()>=0,result.defaultOutput,tr("Output unavailable"));
        inputEntries_=inputs;outputEntries_=outputs;
        const bool wasLoading=!devicesLoaded_;
        devicesLoaded_=true;
        const bool locked=captureState==static_cast<int>(voracle::recovery::State::Running);
        input->setEnabled(!locked);output->setEnabled(!locked);
        if(wasLoading){
            voracle::startup::timer().mark("devices-ready");
            if(!worker)status->setText(selectionPresent(inputEntries_,input->currentIndex())&&selectionPresent(outputEntries_,output->currentIndex())?tr("CPU ready"):tr("No audio devices found"));
        }
        updateStartEnabled();
        // While parked waiting for the selected microphone, a present
        // selection wakes the worker's backoff wait for an immediate retry.
        // The worker re-checks presence itself before opening any stream, so
        // shortcuts here cannot start a wrong device.
        if(worker&&captureState==static_cast<int>(voracle::recovery::State::WaitingDevice)&&selectionPresent(inputEntries_,input->currentIndex()))
            worker->notifyDeviceAvailable();
    }
    void startEnumeration(){
        if(!deviceThread){
            deviceThread=new QThread;
            deviceExecutor=new DeviceEnumerationExecutor;
            deviceExecutor->moveToThread(deviceThread);
            connect(deviceThread,&QThread::finished,deviceExecutor,&QObject::deleteLater);
            connect(deviceExecutor,&DeviceEnumerationExecutor::enumerationFinished,this,&Window::onEnumerationFinished);
            deviceThread->start();
            auto *executor=deviceExecutor;
            QObject *context=this;
            std::function<void()> changed=[this]{requestDeviceRefresh();};
            QMetaObject::invokeMethod(executor,[executor,context,changed]{executor->init(context,changed);},Qt::QueuedConnection);
        }
        deviceExecutor->queuedGeneration_.store(deviceRefresh_.generation());
        QMetaObject::invokeMethod(deviceExecutor,&DeviceEnumerationExecutor::doEnumerate,Qt::QueuedConnection);
    }
    // Cancels any pending enumeration (checked between/inside backend
    // calls on the worker thread) and asks its event loop to exit. Never
    // blocks: callers that must wait use a bounded QThread::wait.
    void stopDeviceEnumeration(){
        if(!deviceExecutor)return;
        deviceExecutor->stopping_.store(true);
        QMetaObject::invokeMethod(deviceExecutor,[]{QThread::currentThread()->quit();},Qt::QueuedConnection);
    }
    // Coalescing entry point for every refresh trigger (initial load,
    // hotplug signal, Linux polling timer): at most one enumeration runs at
    // a time and requests arriving during a run collapse into one follow-up.
    void requestDeviceRefresh(){
        if(deviceRefresh_.request())startEnumeration();
    }
    void onDevicesChanged(){requestDeviceRefresh();}
    void onEnumerationFinished(quint64 generation,voracle::devices::Enumeration result){
        bool restart=false;
        if(!deviceRefresh_.finish(generation,restart))return;  // stale or shutting down
        applyDevices(result);
        if(voracle::startup::enabled()){
            char stage[64];
            std::snprintf(stage,sizeof(stage),"devices-applied worker=%lldms",(long long)result.durationMs);
            voracle::startup::timer().mark(stage);
        }
        if(restart)startEnumeration();
    }
    void environmentPanel(QVBoxLayout* a){
        section(a,tr("POST-TREATMENT EFFECTS"));
        auto *choice=new QComboBox;choice->addItem(tr("No effect"),"off");
        QDir dir(envRoot+"/profiles");
        for(const auto &name:dir.entryList({"*.json"},QDir::Files)){
            QFile f(dir.filePath(name));if(!f.open(QIODevice::ReadOnly))continue;
            auto cfg=QJsonDocument::fromJson(f.readAll()).object();auto id=cfg.value("id").toString();
            auto asset=cfg.value("asset").toString();
            if(id.isEmpty()||!asset.startsWith("environmental/ambiences/")||!QFile::exists(QDir(QCoreApplication::applicationDirPath()).filePath(asset)))continue;
            envProfiles.insert(id,cfg);
            // Preset labels in the asset JSON are the English source strings;
            // tr() resolves them per catalog, exactly like the previous
            // per-id mapping (same strings for all 10 shipped presets).
            choice->addItem(tr(qPrintable(cfg.value("label").toString(id))),id);
        }
        a->addWidget(choice);a->addWidget(label(tr("Profile applies at the next start, settings in real time."),"muted"));
        auto *controls=new QWidget;auto *layout=new QVBoxLayout(controls);a->addWidget(controls);
        auto populate=[=,this]{
            while(auto *item=layout->takeAt(0)){delete item->widget();delete item;}
            QString id=choice->currentData().toString();prefs.setValue("environmentProfile",id);
            if(id=="off")return;
            QString k="env_"+id+"_";
            range(layout,tr("Ambience volume"),k+"ambience",0,200,100,"%");
            range(layout,tr("Voice gain (relative)"),k+"voice",-12,6,0," dB");
            range(layout,tr("Filter intensity"),k+"intensity",0,100,100,"%");
            range(layout,tr("High-pass"),k+"hp",20,1000,20," Hz");
            range(layout,tr("Low-pass limit"),k+"lp",2000,12000,12000," Hz");
            for(auto *slider:controls->findChildren<QSlider*>())connect(slider,&QSlider::valueChanged,this,[this]{updateEnvironment();});
            auto *reset=new QPushButton(tr("Reset"));layout->addWidget(reset);
            connect(reset,&QPushButton::clicked,this,[=,this]{
                const int defaults[]={100,0,100,20,12000};int i=0;
                for(auto *slider:controls->findChildren<QSlider*>())if(i<5)slider->setValue(defaults[i++]);
                updateEnvironment();
            });
        };
        choice->setCurrentIndex(qMax(0,choice->findData(prefs.value("environmentProfile","off"))));
        connect(choice,&QComboBox::currentIndexChanged,this,[populate](int){populate();});populate();
    }
#endif
    static void restartApp(){
        // The replacement launch carries --voracle-restart: it waits for
        // this instance to exit and becomes the primary instead of asking
        // the outgoing instance to restore itself (see main()).
        QStringList args=QCoreApplication::arguments().mid(1);
        if(!args.contains(QStringLiteral("--voracle-restart")))args.append(QStringLiteral("--voracle-restart"));
        QProcess::startDetached(QCoreApplication::applicationFilePath(),args);
        QCoreApplication::quit();
    }
    void importPack(){
        QString path=QFileDialog::getOpenFileName(this,tr("Import voice pack"),{},tr("Voice pack (*.zip);;All files (*)"));
        if(path.isEmpty())return;
        QApplication::setOverrideCursor(Qt::BusyCursor);
        try{
            voracle::packs::VoicePackStore store(packsRoot);
            auto pack=store.importZip(path);
            QApplication::restoreOverrideCursor();
            QMessageBox::information(this,tr("Pack imported"),tr("%1 v%2").arg(pack.name,pack.version));
            restartApp();
        }catch(const std::exception &e){
            QApplication::restoreOverrideCursor();
            QMessageBox::warning(this,tr("Import failed"),QString::fromUtf8(e.what()));
        }
    }
    void showWindow(){
        showNormal();raise();activateWindow();
    }
    // Explicit quit from the tray (or app shutdown): stop capture and
    // cancel recovery first; the window destructor waits for the
    // worker thread, so no stream outlives the app.
    void quitFromTray(){
        quitting=true;
        if(tray)tray->hide();
#ifdef VORACLE_AUDIO
        if(worker)worker->stop();
#endif
        QApplication::quit();
    }
    void setupTray(){
        trayAvailable=QSystemTrayIcon::isSystemTrayAvailable();
        connect(qApp,&QApplication::aboutToQuit,this,[this]{
            quitting=true;
            if(tray)tray->hide();
#ifdef VORACLE_AUDIO
            deviceRefresh_.invalidate();
            stopDeviceEnumeration();
            if(worker)worker->stop();
#endif
        });
        if(!trayAvailable){voracle::startup::timer().mark("tray-skipped");return;}  // closeEvent then closes normally
        auto *menu=new QMenu(this);
        auto *showAction=menu->addAction(tr("Show"));
        connect(showAction,&QAction::triggered,this,[this]{showWindow();});
        auto *quitAction=menu->addAction(tr("Quit"));
        connect(quitAction,&QAction::triggered,this,[this]{quitFromTray();});
        tray=new QSystemTrayIcon(this);
        tray->setIcon(QIcon(":/voracle/icon.png"));
        tray->setToolTip(QStringLiteral("Voracle"));
        tray->setContextMenu(menu);
        connect(tray,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason reason){
            if(reason==QSystemTrayIcon::Trigger||reason==QSystemTrayIcon::DoubleClick)showWindow();
        });
        tray->show();
        voracle::startup::timer().mark("tray-shown");
    }
protected:
    // Close hides to the tray while capture continues; without a tray
    // (or when quitting for real) the window closes normally instead
    // of trapping an invisible app.
    void closeEvent(QCloseEvent *event) override {
        if(voracle::tray::closeAction(trayAvailable,quitting)==voracle::tray::CloseAction::HideToTray){
            hide();event->ignore();return;
        }
        quitting=true;
        if(tray)tray->hide();
#ifdef VORACLE_AUDIO
        deviceRefresh_.invalidate();
        stopDeviceEnumeration();
        if(worker)worker->stop();
#endif
        event->accept();
    }
private:
    void confirmDeletePack(const voracle::packs::PackInfo &pack){
        if(QMessageBox::question(this,tr("Delete pack"),tr("Delete \"%1\"? Built-in voices are not affected.").arg(pack.name))!=QMessageBox::Yes)return;
        voracle::packs::VoicePackStore store(packsRoot);
        if(!store.remove(pack.packId)){QMessageBox::warning(this,tr("Delete failed"),tr("Could not delete this pack."));return;}
        QString selected=prefs.value("selectedVoiceId").toString();
        if(selected.startsWith(pack.packId+":"))prefs.setValue("selectedVoiceId",catalog.defaultVoice.id);
        restartApp();
    }
public:
    // Second launch of the same user: restore exactly like the tray
    // icon's Show/activation does. Capture keeps running untouched.
    void restoreFromSecondLaunch(){showWindow();}
    ~Window(){
        if(tray)tray->hide();
#ifdef VORACLE_AUDIO
        // Drop late enumeration results first, then stop the workers. Both
        // workers observe stop and exit; the waits are bounded so a stuck
        // backend call at teardown cannot hang shutdown forever.
        deviceRefresh_.invalidate();
        stopDeviceEnumeration();
        if(worker){
            worker->stop();
            if(!worker->wait(2000)){
                // Stream teardown is stuck (device/driver). Detach the
                // object instead of blocking the UI: it deletes itself
                // once the thread finally finishes.
                connect(worker,&QThread::finished,worker,&QObject::deleteLater);
            }else{
                worker->deleteLater();
            }
            worker=nullptr;
        }
        if(deviceThread){
            if(deviceThread->wait(2000))deviceThread->deleteLater();
            else connect(deviceThread,&QThread::finished,deviceThread,&QObject::deleteLater);
            deviceThread=nullptr;deviceExecutor=nullptr;  // executor self-deletes on thread finish
        }
#endif
    }
    Window(){
        voracle::startup::timer().mark("window-ctor-enter");
        setWindowTitle("Voracle");setMinimumWidth(350);resize(390,qMin(620,QGuiApplication::primaryScreen()->availableGeometry().height()-48));
        auto *root=new QVBoxLayout(this);root->setContentsMargins(0,0,0,0);root->addWidget(pages);
        QVBoxLayout *footer=nullptr;auto *l=page(&footer);auto *header=new QHBoxLayout;header->addWidget(label("Voracle","heading"));header->addStretch();
        auto *settings=new QPushButton(QString::fromUtf8("⚙"));settings->setAccessibleName(tr("Settings"));header->addWidget(settings);l->addLayout(header);
        auto *hero=panel(l);auto *summary=new QHBoxLayout;summary->addWidget(new Mic);auto *info=new QVBoxLayout;info->setSpacing(2);
        info->addWidget(label(tr("Virtual microphone"),"subheading"));status->setWordWrap(true);status->setObjectName("section");info->addWidget(status);summary->addLayout(info,1);hero->addLayout(summary);
        QFile catalogFile(":/voracle/voice-catalog.json");
        if(!catalogFile.open(QIODevice::ReadOnly)) throw std::runtime_error("Missing voice catalog");
        auto builtinCatalog=QJsonDocument::fromJson(catalogFile.readAll()).object();
        if(builtinCatalog.value("voices").toArray().isEmpty()) throw std::runtime_error("Empty voice catalog");
        catalog=voracle::packs::loadCatalog(builtinCatalog,packsRoot);
        voracle::startup::timer().mark("catalog-loaded");
        QMap<QString,QString> packNames;
        QMap<QString,QString> packIconPaths;
        for(const auto &pack:catalog.packs){packNames.insert(pack.packId,pack.name);if(!pack.iconPath.isEmpty())packIconPaths.insert(pack.packId,pack.iconPath);}
        // Voice icons were header-validated (<=512 px, <=1 MiB) at import;
        // anything failing to decode falls back to the generic app icon.
        auto packIcon=[&](const QString &path){
            QImage image;
            if(!path.isEmpty()&&image.load(path)&&image.width()>0&&image.width()<=512&&image.height()>0&&image.height()<=512)
                return QIcon(QPixmap::fromImage(image));
            return QIcon(":/voracle/icon.png");
        };
        auto *voice=new QComboBox;
        for(const auto &v:catalog.voices){
            QString display=v.label;
            if(!v.packId.isEmpty())display=tr("%1 · %2").arg(packNames.value(v.packId,v.packId),v.label);
            QJsonObject item{{"id",v.id},{"label",v.label},{"speaker",v.speaker},{"pitch",v.pitch},{"builtin",v.builtin},{"modelsDir",v.modelsDir}};
            QString iconPath=!v.iconPath.isEmpty()?v.iconPath:packIconPaths.value(v.packId);
            voice->addItem(packIcon(iconPath),display,item);
        }
        QString selected=prefs.value("selectedVoiceId",catalog.defaultVoice.id).toString();
        int selectedIndex=-1, defaultIndex=0;
        for(int i=0;i<voice->count();++i){auto id=voice->itemData(i).toJsonObject().value("id").toString();if(id==selected)selectedIndex=i;if(id==catalog.defaultVoice.id)defaultIndex=i;}
        voice->setCurrentIndex(selectedIndex<0?defaultIndex:selectedIndex);
        connect(voice,&QComboBox::currentIndexChanged,this,[=,this](int){prefs.setValue("selectedVoiceId",voice->currentData().toJsonObject().value("id").toString());});
        if(voice->count()>1){section(l,tr("VOICES"));l->addWidget(voice);}else{voice->setParent(this);voice->hide();}
        section(l,tr("VOICE PACKS"));
        auto *importButton=new QPushButton(tr("Import voice pack"));l->addWidget(importButton);
        connect(importButton,&QPushButton::clicked,this,[this]{importPack();});
        if(catalog.packs.isEmpty()){l->addWidget(label(tr("No imported packs"),"muted"));}
        for(const auto &pack:catalog.packs){
            auto *row=new QHBoxLayout;
            auto *packIconLabel=new QLabel;
            packIconLabel->setPixmap(packIcon(pack.iconPath).pixmap(40,40));
            packIconLabel->setFixedSize(40,40);packIconLabel->setScaledContents(true);
            packIconLabel->setAccessibleName(tr("Pack icon"));
            row->addWidget(packIconLabel);
            row->addWidget(label(tr("%1 · v%2").arg(pack.name,pack.version)));row->addStretch();
            auto *remove=new QPushButton(tr("Delete"));remove->setAccessibleName(tr("Delete pack %1").arg(pack.name));
            connect(remove,&QPushButton::clicked,this,[=,this]{confirmDeletePack(pack);});
            row->addWidget(remove);l->addLayout(row);
        }
        auto *enhance=new QCheckBox(tr("Source signal enhancement"));
        enhance->setChecked(prefs.value("sourceEnhance",true).toBool());
        connect(enhance,&QCheckBox::toggled,this,[this](bool v){prefs.setValue("sourceEnhance",v);pushLive();});
        l->addWidget(enhance);range(l,tr("Additional pitch"),"beatricePitch",-12,12,0,tr(" semitones"));
#ifdef VORACLE_AUDIO
        section(l,tr("DEVICES"));
        // Initial loading state: enumeration runs on the device worker,
        // Start stays disabled until a valid device pair is applied (see
        // applyDevices/updateStartEnabled). Kick it off here, before the
        // rest of the UI is built, so it overlaps the remaining layout work.
        status->setText(tr("Detecting audio devices..."));
        input->setEnabled(false);output->setEnabled(false);
        voracle::startup::timer().mark("devices-requested");
        requestDeviceRefresh();
#ifndef _WIN32
        // PulseAudio's simple API has no hotplug signal: poll the pactl
        // listing (off-thread and coalesced) while capture is intended, so
        // a reconnected microphone is picked up promptly.
        deviceTimer=new QTimer(this);deviceTimer->setInterval(3000);
        connect(deviceTimer,&QTimer::timeout,this,[this]{onDevicesChanged();});
#endif
        l->addWidget(label(tr("Microphone"),"muted"));l->addWidget(input);
        l->addWidget(label(tr("Output / virtual cable"),"muted"));l->addWidget(output);
#endif
        section(l,tr("CONTROLS"));range(l,tr("Input volume"),"inputGain",0,200,100,"%");range(l,tr("Output volume"),"volume",0,200,80,"%");
        section(l,tr("NOISE REDUCTION"));auto *row=new QHBoxLayout;
        for(int i=0;i<2;++i){auto *w=new QFrame;w->setObjectName("panel");auto *v=new QVBoxLayout(w);noise(v,i?tr("Output"):tr("Input"),i?"rnnoisePost":"rnnoise",i,i?70:100);row->addWidget(w);}
        l->addLayout(row);auto *start=new QPushButton(tr("Start conversion"));start->setObjectName("primary");start->setEnabled(false);footer->addWidget(start);l->addStretch();
#ifdef VORACLE_AUDIO
        startButton=start;
        connect(start,&QPushButton::clicked,this,[=,this]{
            if(worker){worker->stop();start->setEnabled(false);return;}
            // Re-validate at click time: Start is gated on the applied
            // enumeration, but a refresh may have landed since.
            if(!devicesLoaded_||!voracle::devices::selectionPresent(inputEntries_,input->currentIndex())||!voracle::devices::selectionPresent(outputEntries_,output->currentIndex())){requestDeviceRefresh();updateStartEnabled();return;}
            auto selectedVoice=voice->currentData().toJsonObject();
            QString models=selectedVoice.value("modelsDir").toString();
            if(models.isEmpty()){
                models=QDir(QCoreApplication::applicationDirPath()).filePath("models");
                if(!QFile::exists(models+"/phone.weights")){models=QFileDialog::getExistingDirectory(this,tr("Models folder"));if(models.isEmpty())return;}
            }
            worker=new AudioWorker;
            worker->models=models;worker->speaker=selectedVoice.value("speaker").toInt();
            worker->basePitch=selectedVoice.value("pitch").toInt();
            #ifdef _WIN32
            worker->source=QString::fromUtf8(input->currentData().toByteArray());worker->sink=QString::fromUtf8(output->currentData().toByteArray());
#else
            worker->source=input->currentData().toByteArray();worker->sink=output->currentData().toByteArray();
#endif
            worker->buffer=prefs.value("bufferMs",350).toInt();
            applyPrefsToLive(worker->live);
            worker->environmentId=prefs.value("environmentProfile","off").toString();
            auto cfg=envProfiles.value(worker->environmentId).toObject();
            if(!cfg.isEmpty()){
                worker->environment.path=QDir(QCoreApplication::applicationDirPath()).filePath(cfg.value("asset").toString()).toStdString();
                worker->environment.voice=cfg.value("voice_gain_db").toDouble();
                worker->environment.ambience=cfg.value("ambience_gain_db").toDouble(-45);
                worker->environment.lowpass=cfg.value("voice_ambience_lowpass_hz").toDouble();
            }
            updateEnvironment();
            connect(worker,&AudioWorker::message,status,&QLabel::setText);
            // Session stage: distinguish a slow device open (activation /
            // stream start) from slow model construction (see live.hpp).
            connect(worker,&AudioWorker::stageChanged,this,[this](int stage){status->setText(stage==1?tr("Loading models..."):tr("Opening audio devices..."));});
            connect(worker,&AudioWorker::captureStateChanged,this,[this](int state,int delayMs,int){
                using State=voracle::recovery::State;
                const auto previous=static_cast<State>(captureState);
                const auto current=static_cast<State>(state);
                captureState=state;
                // Devices stay locked while streaming; during a recovery
                // wait they are unlocked and switching device cancels it.
                input->setEnabled(current!=State::Running);
                output->setEnabled(current!=State::Running);
                if(current==State::WaitingRetry)status->setText(tr("Audio interrupted. Retrying in %1 s...").arg(delayMs/1000));
                else if(current==State::WaitingDevice)status->setText(tr("Audio device disconnected. Waiting for it to return..."));
                else if(current==State::Running&&(previous==State::WaitingRetry||previous==State::WaitingDevice))status->setText(tr("Audio device reconnected."));
                else if(current==State::Failed)status->setText(tr("Audio recovery failed. Press Start conversion to try again."));
            });
            connect(worker,&QThread::finished,this,[=,this]{
                worker->deleteLater();worker=nullptr;start->setText(tr("Start conversion"));input->setEnabled(true);output->setEnabled(true);updateStartEnabled();
#ifndef _WIN32
                if(deviceTimer)deviceTimer->stop();
#endif
                if(captureState==static_cast<int>(voracle::recovery::State::WaitingRetry)||captureState==static_cast<int>(voracle::recovery::State::WaitingDevice))status->setText(tr("CPU ready"));
                captureState=static_cast<int>(voracle::recovery::State::Stopped);
            });
            start->setText(tr("Stop"));input->setEnabled(false);output->setEnabled(false);status->setText(tr("Opening audio devices..."));captureState=static_cast<int>(voracle::recovery::State::Running);worker->start();
#ifndef _WIN32
            deviceTimer->start();
#endif
        });
#endif
#ifdef VORACLE_AUDIO
        // Switching device during a recovery wait cancels it; the new
        // selection applies at the next manual start, never silently.
        connect(input,&QComboBox::activated,this,[this,start](int){if(worker){worker->stop();start->setEnabled(false);}});
        connect(output,&QComboBox::activated,this,[this,start](int){if(worker){worker->stop();start->setEnabled(false);}});
        // Keep Start's validity in sync with the selection (e.g. picking a
        // valid device after the selected one became unavailable).
        connect(input,&QComboBox::currentIndexChanged,this,[this](int){updateStartEnabled();});
        connect(output,&QComboBox::currentIndexChanged,this,[this](int){updateStartEnabled();});
#endif
        auto *a=page();auto *back=new QPushButton(tr("Back"));a->addWidget(back);a->addWidget(label(tr("Advanced settings"),"heading"));
        auto toggleRow=[this](QVBoxLayout *l,const QString &name,const QString &key,bool def){
            auto *r=new QHBoxLayout;r->addWidget(label(name));r->addStretch();
            auto *t=new Toggle;t->setAccessibleName(name);t->setFixedSize(48,28);t->setChecked(prefs.value(key,def).toBool());
            connect(t,&QCheckBox::toggled,this,[=,this](bool v){prefs.setValue(key,v);pushLive();});
            r->addWidget(t);l->addLayout(r);
        };
        section(a,tr("AUDIO"));
        range(a,tr("Audio buffer"),"bufferMs",40,350,350," ms",10);a->addWidget(label(tr("Applies at the next start."),"muted"));
        toggleRow(a,tr("Output AGC"),"outputAgc",true);
        section(a,tr("BREATH GATE"));
        toggleRow(a,tr("Breath gate"),"breathGate",false);
        range(a,tr("Breath attenuation"),"breathAttenuation",0,40,16," dB");
        a->addWidget(label(tr("Applies in real time."),"muted"));
#ifdef VORACLE_AUDIO
        environmentPanel(a);
#endif
        a->addStretch();
        connect(settings,&QPushButton::clicked,this,[this]{pages->setCurrentIndex(1);});connect(back,&QPushButton::clicked,this,[this]{pages->setCurrentIndex(0);});
        setupTray();
        voracle::startup::timer().mark("window-built");
    }
};
int main(int argc,char **argv){
    auto &startupTimer=voracle::startup::timer();
    startupTimer.begin();
    startupTimer.mark("main-enter");
    QApplication app(argc,argv);
    startupTimer.mark("qt-app");
    // Automatic UI language from the system locale (regional variants fall
    // back to the base language, unsupported locales to English; see
    // locale.hpp). Catalogs are embedded, so no external files are needed
    // on Windows or Linux.
    QTranslator translator;
    const QString lang=voracle::locale::resolve(QLocale::system().name(),{QStringLiteral("en"),QStringLiteral("fr"),QStringLiteral("de"),QStringLiteral("es"),QStringLiteral("it"),QStringLiteral("pt"),QStringLiteral("ru"),QStringLiteral("tr"),QStringLiteral("ar"),QStringLiteral("hi"),QStringLiteral("zh"),QStringLiteral("ja"),QStringLiteral("ko"),QStringLiteral("id"),QStringLiteral("th"),QStringLiteral("vi")});
    if(translator.load(QStringLiteral("voracle_")+lang,QStringLiteral(":/voracle/translations"))||
       translator.load(QStringLiteral("voracle_en"),QStringLiteral(":/voracle/translations")))
        app.installTranslator(&translator);
    QTranslator qtTranslator;
    if(qtTranslator.load(QLocale(),QStringLiteral("qtbase"),QStringLiteral("_"),QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        app.installTranslator(&qtTranslator);
    // Arabic is right-to-left: mirror the layout so controls read naturally.
    if(lang==QLatin1String("ar"))app.setLayoutDirection(Qt::RightToLeft);
    app.setStyle("Fusion");app.setWindowIcon(QIcon(":/voracle/icon.png"));
    app.setStyleSheet(R"(
QWidget{background:#0d1119;color:#e6edf3;font-size:13px;}
QFrame#panel{background:#161b22;border:1px solid #26363e;border-radius:16px;}
QFrame#panel QLabel,QFrame#panel QCheckBox,QFrame#panel QSlider{background:transparent;}
QLabel#heading{font-size:21px;font-weight:700;} QLabel#subheading{font-size:15px;font-weight:600;}
QLabel#muted{color:#9aabb5;} QLabel#section{color:#00c9b0;font-weight:600;}
QPushButton,QComboBox{background:#161b22;border:1px solid #26363e;border-radius:12px;padding:6px 9px;min-height:18px;}
QPushButton:hover,QComboBox:hover{border-color:#00c9b0;}
QPushButton#primary{background:#00c9b0;color:#0d1119;font-weight:600;}
QPushButton#primary:disabled{background:#285b59;color:#9aabb5;}
QSlider::groove:horizontal{height:5px;background:#46525b;border-radius:2px;}
QSlider::sub-page:horizontal{background:#00c9b0;border-radius:2px;}
QSlider::handle:horizontal{background:#00c9b0;width:14px;margin:-5px 0;border-radius:7px;}
)");
    startupTimer.mark("qt-setup");
    // Single instance per user (see single-instance.hpp): acquire before
    // the window (and with it any audio setup) exists. A duplicate launch
    // asks this instance to restore its window, then exits promptly; the
    // restart handshake (--voracle-restart, internal) instead waits for
    // the outgoing instance to release the lock.
    const bool restartWait=app.arguments().contains(QStringLiteral("--voracle-restart"));
    voracle::instance::SingleInstance singleInstance(voracle::instance::defaultPaths());
    const auto instanceResult=singleInstance.acquire(restartWait?voracle::instance::AcquireMode::WaitForPrimaryExit:voracle::instance::AcquireMode::ActivatePrimary);
    if(instanceResult.role==voracle::instance::Role::DuplicateNotified){
        startupTimer.mark("single-instance-duplicate");
        return 0;
    }
    if(instanceResult.role==voracle::instance::Role::Failed){
        startupTimer.mark("single-instance-failed");
        if(app.arguments().contains("--smoke")||QGuiApplication::platformName()==QLatin1String("offscreen"))
            std::fprintf(stderr,"%s\n",qPrintable(instanceResult.diagnostic));
        else
            QMessageBox::critical(nullptr,QCoreApplication::translate("main","Voracle"),instanceResult.diagnostic);
        return 1;
    }
    startupTimer.mark("single-instance-primary");
    Window w;w.show();
    // Declared before w, so it outlives the window: the lock stays held
    // until after the window and its workers are gone.
    singleInstance.setActivationHandler([&w]{w.restoreFromSecondLaunch();});
    startupTimer.mark("window-shown");
    QTimer::singleShot(0,&app,[&startupTimer]{startupTimer.mark("first-loop-turn");});
    if(app.arguments().contains("--smoke"))QTimer::singleShot(100,&app,&QApplication::quit);
    return app.exec();
}

#ifdef VORACLE_AUDIO
#include "main.moc"
#endif
