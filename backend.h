#ifndef BACKEND_H
#define BACKEND_H

#include <QObject>
#include <QQmlEngine>
#include <QString>
class Backend : public QObject
{
    Q_OBJECT
    QML_ELEMENT
public:
    explicit Backend(QObject *parent = nullptr);
    Q_PROPERTY(QString text READ text /*WRITE setText*/ NOTIFY textChanged FINAL);

    //set value
    QString text() const;

signals:
    void textChanged();
};

#endif // BACKEND_H
