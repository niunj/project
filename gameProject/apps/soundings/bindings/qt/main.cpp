#include "soundings.h"
#include <QApplication>
#include <QFile>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QWidget>
#include <cstdio>

class ChartWidget final : public QWidget {
  snd_view *chart = snd_create();
  QImage frame;
  QPoint last;
  bool dirty = true;

public:
  ChartWidget() {
    setWindowTitle("Soundings | Preview only");
    resize(960, 640);
  }
  ~ChartWidget() override { snd_destroy(chart); }
  bool load(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 67108864)
      return false;
    const QByteArray bytes = file.readAll();
    if (!snd_open(chart, reinterpret_cast<const uint8_t *>(bytes.constData()),
                  bytes.size())) {
      qWarning("%s", snd_error(chart));
      return false;
    }
    dirty = true;
    update();
    return true;
  }
  bool refresh() {
    if (frame.size() != size()) {
      if (!snd_resize(chart, width(), height()))
        return false;
      frame = QImage(size(), QImage::Format_RGBA8888);
      snd_fit(chart);
      dirty = true;
    }
    if (dirty && !snd_render(chart, frame.bits(), frame.sizeInBytes()))
      return false;
    dirty = false;
    return true;
  }
  bool save(const QString &path) { return refresh() && frame.save(path); }

protected:
  void paintEvent(QPaintEvent *) override {
    if (refresh()) {
      QPainter painter(this);
      painter.drawImage(0, 0, frame);
    }
  }
  void mousePressEvent(QMouseEvent *e) override {
    last = e->pos();
    setWindowTitle(QString::fromUtf8(snd_pick(chart, last.x(), last.y())));
  }
  void mouseMoveEvent(QMouseEvent *e) override {
    QPoint d = e->pos() - last;
    last = e->pos();
    snd_pan(chart, d.x(), d.y());
    dirty = true;
    update();
  }
  void wheelEvent(QWheelEvent *e) override {
    auto p = e->position();
    snd_zoom(chart, e->angleDelta().y() > 0 ? 1.25 : 0.8, p.x(), p.y());
    dirty = true;
    update();
  }
};
int main(int argc, char **argv) {
  QApplication app(argc, argv);
  ChartWidget widget;
  if (argc > 1 && !widget.load(QString::fromLocal8Bit(argv[1])))
    return 1;
  if (argc > 2)
    return widget.save(QString::fromLocal8Bit(argv[2])) ? 0 : 2;
  widget.show();
  return app.exec();
}
