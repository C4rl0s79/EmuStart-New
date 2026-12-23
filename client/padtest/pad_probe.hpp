#pragma once

// Wszystkie pady widoczne w Windows dwiema drogami: XInput (pady Xbox) i SDL (reszta). Emulatory używają
// jednej z nich.

#include <QObject>
#include <QTimer>
#include <QVariantList>

class PadProbe : public QObject {
    Q_OBJECT
    // Wpis: api, name, id, kind, problem (puste = w porządku). `live` ma tę samą kolejność: buttons, axes.
    Q_PROPERTY(QVariantList pads READ pads NOTIFY padsChanged)
    Q_PROPERTY(QVariantList live READ live NOTIFY liveChanged)
    Q_PROPERTY(QString verdict READ verdict NOTIFY padsChanged)
    Q_PROPERTY(QString saved READ saved NOTIFY savedChanged)

public:
    explicit PadProbe(QObject* parent = nullptr);
    PadProbe(const PadProbe&) = delete;
    PadProbe& operator=(const PadProbe&) = delete;
    PadProbe(PadProbe&&) = delete;
    PadProbe& operator=(PadProbe&&) = delete;
    ~PadProbe() override;

    [[nodiscard]] QVariantList pads() const { return pads_; }
    [[nodiscard]] QVariantList live() const { return live_; }
    [[nodiscard]] QString verdict() const { return verdict_; }
    [[nodiscard]] QString saved() const { return saved_; }
    [[nodiscard]] QString report() const;
    // Raport obok programu: `raport-pada.txt`.
    Q_INVOKABLE void save();
    Q_INVOKABLE void rumble(int index);

signals:
    void padsChanged();
    void liveChanged();
    void savedChanged();

private:
    void poll();

    QTimer timer_;
    QVariantList pads_;
    QVariantList live_;
    QString verdict_;
    QString saved_;
    bool sdl_ = false;
};
