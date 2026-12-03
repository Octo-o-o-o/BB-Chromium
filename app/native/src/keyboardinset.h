#ifndef BB10_BROWSER_KEYBOARDINSET_H
#define BB10_BROWSER_KEYBOARDINSET_H

#include <QObject>
#include <bb/AbstractBpsEventHandler>

// Passport draws a symbol row, and sometimes a taller pad, over the bottom of
// the glass. Q10 and Classic do not, and this object stays at zero there.
class KeyboardInset : public QObject, public bb::AbstractBpsEventHandler {
    Q_OBJECT
    Q_PROPERTY(int height READ height NOTIFY heightChanged)
    Q_PROPERTY(int softRow READ softRow CONSTANT)
    Q_PROPERTY(int limit READ limit CONSTANT)

public:
    explicit KeyboardInset(QObject *parent = 0);

    int height() const { return m_height; }
    int softRow() const { return m_softRow; }
    int limit() const { return m_limit; }

    virtual void event(bps_event_t *event);

signals:
    void heightChanged();

private:
    void publish();
    int coveredFromTop(int top) const;
    void setHeight(int height);

    int m_height;
    int m_softRow;
    int m_limit;
    int m_screenHeight;
    int m_vkHeight;
    int m_navCovered;
    int m_vkDomain;
    int m_navDomain;
    bool m_passport;
};

#endif
