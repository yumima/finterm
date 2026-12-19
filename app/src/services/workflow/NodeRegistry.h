#pragma once

#include "screens/node_editor/NodeEditorTypes.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace finterm::workflow {

/// Singleton registry of all available node type definitions.
class NodeRegistry {
  public:
    static NodeRegistry& instance();

    void register_type(NodeTypeDef def);
    const NodeTypeDef* find(const QString& type_id) const;
    QVector<NodeTypeDef> all() const;
    /// The category's node types a user can add (retired ones excluded).
    QVector<NodeTypeDef> by_category(const QString& category) const;
    QStringList categories() const;

  private:
    NodeRegistry();
    void register_builtin_nodes();

    QHash<QString, NodeTypeDef> registry_;
};

} // namespace finterm::workflow
