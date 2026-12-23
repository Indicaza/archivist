#include <QtCore>
#include <QtNetwork>
class Body final : public QIODevice {
public: explicit Body(QByteArray b):m(std::move(b)){open(QIODevice::ReadOnly|QIODevice::Unbuffered);}
 qint64 size() const override {return m.size();}
 bool reset() override {++resets; return !s && QIODevice::reset();}
 bool seek(qint64 p) override {return !s && QIODevice::seek(p);}
 static inline int resets=0;
protected: qint64 readData(char*d,qint64 n) override {s=true; auto c=qMin(n,m.size()-pos()); memcpy(d,m.constData()+pos(),c); return c;}
 qint64 writeData(const char*,qint64) override {return -1;}
private: QByteArray m; bool s=false; };
int main(int c,char**v){ QCoreApplication a(c,v);
 for(int round=0;round<4;++round) for(bool once:{false,true}) for(bool used:{false,true}) {
  QTcpServer s; int got=0; QObject::connect(&s,&QTcpServer::newConnection,[&]{while(auto*k=s.nextPendingConnection())QObject::connect(k,&QTcpSocket::readyRead,k,[k,&got]{++got;k->readAll();k->abort();});});
  s.listen(QHostAddress::LocalHost); const auto port=s.serverPort();
  auto post=[&](const char*what){ QNetworkAccessManager m; QNetworkRequest r(QUrl(QString("http://127.0.0.1:%1/x").arg(port))); r.setHeader(QNetworkRequest::ContentTypeHeader,"text/plain"); Body::resets=0; QNetworkReply*p; if(once){auto*b=new Body("hello");p=m.post(r,b);b->setParent(p);}else p=m.post(r,QByteArray("hello")); int sent=0,conn=0; QObject::connect(p,&QNetworkReply::requestSent,[&]{++sent;}); QObject::connect(p,&QNetworkReply::socketStartedConnecting,[&]{++conn;}); QElapsedTimer t;t.start(); QEventLoop l; QObject::connect(p,&QNetworkReply::finished,&l,&QEventLoop::quit); l.exec();
   qInfo().noquote()<<"PROBE"<<qVersion()<<what<<(once?"single-use":"bytes")<<"received"<<got<<"error"<<int(p->error())<<p->errorString()<<"requestSent"<<sent<<"connecting"<<conn<<"resets"<<Body::resets<<"ms"<<t.elapsed(); delete p; };
  if(used) post("dropped "); s.close(); post(used?"closed-after-use":"closed-unused"); }
}
