#include <QtWidgets>
#include <QPainter>
#include <QProcess>
#include "voice-packs.hpp"
#ifdef VORACLE_AUDIO
#include "live.hpp"
#include <QThread>
#ifdef _WIN32
#include <QtMultimedia>
#endif
class AudioWorker : public QThread {
 Q_OBJECT
 public: QString models,source,sink; int speaker=0,shift=0,buffer=350; bool pre=false,post=true,enhance=true; float preStrength=1,postStrength=.7,inputGain=1,outputGain=.8; std::atomic<bool> stopping{false}; EnvironmentControls environment; QString environmentId;
 void stop(){stopping=true;}
 signals: void message(QString);
 protected: void run() override {try {liveAudio(models.toStdString(),speaker,shift,pre,post,enhance,preStrength,postStrength,inputGain,outputGain,buffer,source.toStdString(),sink.toStdString(),stopping,environment,[this](double r,double a,double b){emit message(QString("RTF %1 | In %2 | Out %3").arg(r,0,'f',2).arg(a,0,'f',1).arg(b,0,'f',1));});}catch(const std::exception& e){emit message(QString::fromUtf8(e.what()));}}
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
#endif
    QString envRoot=QDir(QCoreApplication::applicationDirPath()).filePath("environmental");
    QJsonObject envProfiles;
    QString packsRoot=voracle::packs::defaultPacksRoot();
    voracle::packs::Catalog catalog;
    QSettings prefs{"Voracle","Desktop"};
    QStackedWidget *pages = new QStackedWidget;
    QLabel *status = new QLabel(tr("Moteur audio non connecté"));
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
        auto update=[=,this](int v){caption->setText((name.isEmpty()?QString():name+": ")+QString::number(v)+unit);prefs.setValue(key,v);};
        connect(s,&QSlider::valueChanged,this,update);update(s->value());l->addWidget(caption);l->addWidget(s);
    }
    void noise(QVBoxLayout *l,const QString &name,const QString &key,bool def,int strength){
        auto *r=new QHBoxLayout;r->addWidget(label(name));r->addStretch();
        auto *t=new Toggle;t->setAccessibleName(name);t->setFixedSize(48,28);t->setChecked(prefs.value(key,def).toBool());
        connect(t,&QCheckBox::toggled,this,[=,this](bool v){prefs.setValue(key,v);t->update();});
        r->addWidget(t);l->addLayout(r);range(l,"",key+"Strength",0,100,strength,"%",10);
    }
#ifdef VORACLE_AUDIO
    void updateEnvironment(){
        if(!worker)return;
        QString k="env_"+worker->environmentId+"_";
        auto &e=worker->environment;
        e.volume=prefs.value(k+"ambience",100).toInt();e.gain=prefs.value(k+"voice",0).toInt();
        e.intensity=prefs.value(k+"intensity",100).toInt();e.hp=prefs.value(k+"hp",20).toInt();e.lp=prefs.value(k+"lp",12000).toInt();
    }
    void environmentPanel(QVBoxLayout* a){
        section(a,tr("POST-TREATMENT EFFECTS"));
        auto *choice=new QComboBox;choice->addItem(tr("Aucun effet"),"off");
        QDir dir(envRoot+"/profiles");
        for(const auto &name:dir.entryList({"*.json"},QDir::Files)){
            QFile f(dir.filePath(name));if(!f.open(QIODevice::ReadOnly))continue;
            auto cfg=QJsonDocument::fromJson(f.readAll()).object();auto id=cfg.value("id").toString();
            auto asset=cfg.value("asset").toString();
            if(id.isEmpty()||!asset.startsWith("environmental/ambiences/")||!QFile::exists(QDir(QCoreApplication::applicationDirPath()).filePath(asset)))continue;
            envProfiles.insert(id,cfg);choice->addItem(cfg.value("label").toString(id),id);
        }
        a->addWidget(choice);a->addWidget(label(tr("Profil au prochain démarrage, réglages en direct."),"muted"));
        auto *controls=new QWidget;auto *layout=new QVBoxLayout(controls);a->addWidget(controls);
        auto populate=[=,this]{
            while(auto *item=layout->takeAt(0)){delete item->widget();delete item;}
            QString id=choice->currentData().toString();prefs.setValue("environmentProfile",id);
            if(id=="off")return;
            QString k="env_"+id+"_";
            range(layout,tr("Volume ambiance"),k+"ambience",0,200,100,"%");
            range(layout,tr("Gain voix (relatif)"),k+"voice",-12,6,0," dB");
            range(layout,tr("Intensité des filtres"),k+"intensity",0,100,100,"%");
            range(layout,tr("Passe-haut"),k+"hp",20,1000,20," Hz");
            range(layout,tr("Limite passe-bas"),k+"lp",2000,12000,12000," Hz");
            for(auto *slider:controls->findChildren<QSlider*>())connect(slider,&QSlider::valueChanged,this,[this]{updateEnvironment();});
            auto *reset=new QPushButton("Reset");layout->addWidget(reset);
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
        QProcess::startDetached(QCoreApplication::applicationFilePath(),QCoreApplication::arguments().mid(1));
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
            QMessageBox::information(this,tr("Pack imported"),pack.name+" v"+pack.version);
            restartApp();
        }catch(const std::exception &e){
            QApplication::restoreOverrideCursor();
            QMessageBox::warning(this,tr("Import failed"),QString::fromUtf8(e.what()));
        }
    }
    void confirmDeletePack(const voracle::packs::PackInfo &pack){
        if(QMessageBox::question(this,tr("Delete pack"),tr("Delete \"%1\"? Built-in voices are not affected.").arg(pack.name))!=QMessageBox::Yes)return;
        voracle::packs::VoicePackStore store(packsRoot);
        if(!store.remove(pack.packId)){QMessageBox::warning(this,tr("Delete failed"),tr("Could not delete this pack."));return;}
        QString selected=prefs.value("selectedVoiceId").toString();
        if(selected.startsWith(pack.packId+":"))prefs.setValue("selectedVoiceId",catalog.defaultVoice.id);
        restartApp();
    }
public:
    ~Window(){
#ifdef VORACLE_AUDIO
        if(worker){worker->stop();worker->wait();}
#endif
    }
    Window(){
        setWindowTitle("Voracle");setMinimumWidth(350);resize(390,qMin(620,QGuiApplication::primaryScreen()->availableGeometry().height()-48));
        auto *root=new QVBoxLayout(this);root->setContentsMargins(0,0,0,0);root->addWidget(pages);
        QVBoxLayout *footer=nullptr;auto *l=page(&footer);auto *header=new QHBoxLayout;header->addWidget(label("Voracle","heading"));header->addStretch();
        auto *settings=new QPushButton(QString::fromUtf8("⚙"));settings->setAccessibleName(tr("Paramètres"));header->addWidget(settings);l->addLayout(header);
        auto *hero=panel(l);auto *summary=new QHBoxLayout;summary->addWidget(new Mic);auto *info=new QVBoxLayout;info->setSpacing(2);
        info->addWidget(label(tr("Microphone virtuel"),"subheading"));status->setWordWrap(true);status->setObjectName("section");info->addWidget(status);summary->addLayout(info,1);hero->addLayout(summary);
        QFile catalogFile(":/voracle/voice-catalog.json");
        if(!catalogFile.open(QIODevice::ReadOnly)) throw std::runtime_error("Missing voice catalog");
        auto builtinCatalog=QJsonDocument::fromJson(catalogFile.readAll()).object();
        if(builtinCatalog.value("voices").toArray().isEmpty()) throw std::runtime_error("Empty voice catalog");
        catalog=voracle::packs::loadCatalog(builtinCatalog,packsRoot);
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
            if(!v.packId.isEmpty())display=packNames.value(v.packId,v.packId)+" · "+v.label;
            QJsonObject item{{"id",v.id},{"label",v.label},{"speaker",v.speaker},{"pitch",v.pitch},{"builtin",v.builtin},{"modelsDir",v.modelsDir}};
            QString iconPath=!v.iconPath.isEmpty()?v.iconPath:packIconPaths.value(v.packId);
            voice->addItem(packIcon(iconPath),display,item);
        }
        QString selected=prefs.value("selectedVoiceId",catalog.defaultVoice.id).toString();
        int selectedIndex=-1, defaultIndex=0;
        for(int i=0;i<voice->count();++i){auto id=voice->itemData(i).toJsonObject().value("id").toString();if(id==selected)selectedIndex=i;if(id==catalog.defaultVoice.id)defaultIndex=i;}
        voice->setCurrentIndex(selectedIndex<0?defaultIndex:selectedIndex);
        connect(voice,&QComboBox::currentIndexChanged,this,[=,this](int){prefs.setValue("selectedVoiceId",voice->currentData().toJsonObject().value("id").toString());});
        if(voice->count()>1){section(l,tr("VOIX"));l->addWidget(voice);}else{voice->setParent(this);voice->hide();}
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
            row->addWidget(label(pack.name+" · v"+pack.version));row->addStretch();
            auto *remove=new QPushButton(tr("Delete"));remove->setAccessibleName(tr("Delete pack %1").arg(pack.name));
            connect(remove,&QPushButton::clicked,this,[=,this]{confirmDeletePack(pack);});
            row->addWidget(remove);l->addLayout(row);
        }
        auto *enhance=new QCheckBox(tr("Amélioration du signal source"));
        enhance->setChecked(prefs.value("sourceEnhance",true).toBool());
        connect(enhance,&QCheckBox::toggled,this,[this](bool v){prefs.setValue("sourceEnhance",v);});
        l->addWidget(enhance);range(l,tr("Pitch additionnel"),"beatricePitch",-12,12,0,tr(" demi-tons"));
#ifdef VORACLE_AUDIO
        section(l,tr("PÉRIPHÉRIQUES"));
#ifdef _WIN32
        for(const auto &d:QMediaDevices::audioInputs())input->addItem(d.description(),d.id());
        for(const auto &d:QMediaDevices::audioOutputs())output->addItem(d.description(),d.id());
        input->setCurrentIndex(qMax(0,input->findData(QMediaDevices::defaultAudioInput().id())));
        output->setCurrentIndex(qMax(0,output->findData(QMediaDevices::defaultAudioOutput().id())));
#else
        input->addItem(tr("Par défaut"),QString());output->addItem(tr("Par défaut"),QString());
        for(auto pair:{std::make_pair(input,QString("sources")),std::make_pair(output,QString("sinks"))}){
            QProcess proc;proc.start("pactl",{"list","short",pair.second});
            if(proc.waitForFinished(1000))for(const auto &line:QString::fromUtf8(proc.readAllStandardOutput()).split('\n')){
                auto fields=line.split('\t');if(fields.size()>1)pair.first->addItem(fields[1],fields[1]);
            }
        }
#endif
        l->addWidget(label(tr("Microphone"),"muted"));l->addWidget(input);
        l->addWidget(label(tr("Sortie / câble virtuel"),"muted"));l->addWidget(output);
        status->setText(tr("CPU prêt"));
#endif
        section(l,tr("CONTRÔLES"));range(l,tr("Volume d'entrée"),"inputGain",0,200,100,"%");range(l,tr("Volume de sortie"),"volume",0,200,80,"%");
        section(l,tr("RÉDUCTION DU BRUIT"));auto *row=new QHBoxLayout;
        for(int i=0;i<2;++i){auto *w=new QFrame;w->setObjectName("panel");auto *v=new QVBoxLayout(w);noise(v,i?tr("Sortie"):tr("Entrée"),i?"rnnoisePost":"rnnoise",i,i?70:100);row->addWidget(w);}
        l->addLayout(row);auto *start=new QPushButton(tr("Démarrer la conversion"));start->setObjectName("primary");start->setEnabled(false);footer->addWidget(start);l->addStretch();
#ifdef VORACLE_AUDIO
        start->setEnabled(true);
        connect(start,&QPushButton::clicked,this,[=,this]{
            if(worker){worker->stop();start->setEnabled(false);return;}
            auto selectedVoice=voice->currentData().toJsonObject();
            QString models=selectedVoice.value("modelsDir").toString();
            if(models.isEmpty()){
                models=QDir(QCoreApplication::applicationDirPath()).filePath("models");
                if(!QFile::exists(models+"/phone.weights")){models=QFileDialog::getExistingDirectory(this,tr("Dossier des modèles"));if(models.isEmpty())return;}
            }
            worker=new AudioWorker;
            worker->models=models;worker->speaker=selectedVoice.value("speaker").toInt();
            worker->shift=qBound(-12,selectedVoice.value("pitch").toInt()+prefs.value("beatricePitch",0).toInt(),12);
            #ifdef _WIN32
            worker->source=input->currentText();worker->sink=output->currentText();
#else
            worker->source=input->currentData().toByteArray();worker->sink=output->currentData().toByteArray();
#endif
            worker->buffer=prefs.value("bufferMs",350).toInt();
            worker->enhance=prefs.value("sourceEnhance",true).toBool();
            worker->pre=prefs.value("rnnoise",false).toBool();worker->post=prefs.value("rnnoisePost",true).toBool();
            worker->preStrength=prefs.value("rnnoiseStrength",100).toFloat()/100;worker->postStrength=prefs.value("rnnoisePostStrength",70).toFloat()/100;
            worker->inputGain=prefs.value("inputGain",100).toFloat()/100;worker->outputGain=prefs.value("volume",80).toFloat()/100;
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
            connect(worker,&QThread::finished,this,[=,this]{worker->deleteLater();worker=nullptr;start->setEnabled(true);start->setText(tr("Démarrer la conversion"));input->setEnabled(true);output->setEnabled(true);});
            start->setText(tr("Arrêter"));input->setEnabled(false);output->setEnabled(false);status->setText(tr("Chargement des modèles..."));worker->start();
        });
#endif
        auto *a=page();auto *back=new QPushButton(tr("Retour"));a->addWidget(back);a->addWidget(label(tr("Paramètres avancés"),"heading"));
        section(a,tr("AUDIO"));
        range(a,tr("Buffer audio"),"bufferMs",40,350,350," ms",10);a->addWidget(label(tr("Appliqué au prochain démarrage."),"muted"));
#ifdef VORACLE_AUDIO
        environmentPanel(a);
#endif
        a->addStretch();
        connect(settings,&QPushButton::clicked,this,[this]{pages->setCurrentIndex(1);});connect(back,&QPushButton::clicked,this,[this]{pages->setCurrentIndex(0);});
    }
};
int main(int argc,char **argv){
    QApplication app(argc,argv);app.setStyle("Fusion");app.setWindowIcon(QIcon(":/voracle/icon.png"));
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
    Window w;w.show();
    if(app.arguments().contains("--smoke"))QTimer::singleShot(100,&app,&QApplication::quit);
    return app.exec();
}

#ifdef VORACLE_AUDIO
#include "main.moc"
#endif
