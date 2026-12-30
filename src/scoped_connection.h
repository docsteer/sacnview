#ifndef SRC_SCOPEDCONNECTION_H
#define SRC_SCOPEDCONNECTION_H

#include <QObject>

/**
 * Helper class to store a signal/slot connection that is broken when this instance is deleted or reassigned.
 */
class ScopedConnection
{
public:

    ScopedConnection(QMetaObject::Connection connection)
        : m_connection(std::move(connection))
    {}
    ScopedConnection(const ScopedConnection & other)
        : m_connection(other.m_connection)
    {}
    ScopedConnection(ScopedConnection && other)
        : m_connection(std::move(other.m_connection))
    {}
    ScopedConnection & operator=(const ScopedConnection & other)
    {
        if (this == &other) return *this;
        QObject::disconnect(m_connection);
        m_connection = other.m_connection;
        return *this;
    }
    ScopedConnection & operator=(ScopedConnection && other)
    {
        if (this == &other) return *this;
        QObject::disconnect(m_connection);
        m_connection = std::move(other.m_connection);
        return *this;
    }
    ~ScopedConnection() { QObject::disconnect(m_connection); }
    operator QMetaObject::Connection() { return m_connection; }
    operator QMetaObject::Connection() const { return m_connection; }
    operator bool() const { return m_connection; }

private:

    QMetaObject::Connection m_connection;
};

#endif //SRC_SCOPEDCONNECTION_H
