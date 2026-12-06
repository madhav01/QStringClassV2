#include "backend.h"

Backend::Backend(QObject *parent)
    : QObject{parent}
{}
QString Backend::text() const
{
    return QString{"Hi, I AM Ready!!"};
}