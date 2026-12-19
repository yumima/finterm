#include "screens/node_editor/NodeEditorScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/node_editor/canvas/MiniMap.h"
#include "screens/node_editor/canvas/NodeCanvas.h"
#include "screens/node_editor/canvas/NodeItem.h"
#include "screens/node_editor/canvas/NodeScene.h"
#include "screens/node_editor/palette/NodePalette.h"
#include "screens/node_editor/properties/ExecutionResultsPanel.h"
#include "screens/node_editor/properties/NodePropertiesPanel.h"
#include "screens/node_editor/toolbar/DeployDialog.h"
#include "screens/node_editor/toolbar/NodeEditorToolbar.h"
#include "services/workflow/NodeRegistry.h"
#include "services/workflow/WorkflowService.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QApplication>
#include <QFileDialog>
#include <QFrame>
#include <QDir>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMessageBox>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSplitter>
#include <QStyle>
#include <QUuid>
#include <QVBoxLayout>

namespace finterm::workflow {

NodeEditorScreen::NodeEditorScreen(QWidget* parent)
    : QWidget(parent), undo_stack_(new QUndoStack(this)), auto_save_timer_(new QTimer(this)) {
    build_ui();
    wire_signals();

    // Auto-save every 30 seconds (P3: started/stopped in show/hideEvent)
    auto_save_timer_->setInterval(30000);
    connect(auto_save_timer_, &QTimer::timeout, this, &NodeEditorScreen::on_auto_save);

    LOG_INFO("NodeEditor", "Node editor screen created");
}

void NodeEditorScreen::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);

    // Force the global stylesheet to re-polish this widget tree.
    // Without this, ADS internal container widgets created after qApp->setStyleSheet()
    // don't get the theme applied and fall back to Windows system grey.
    QApplication::style()->polish(this);

    auto_save_timer_->start();
    if (minimap_)
        minimap_->start_tracking();
    // Resume edge animations if execution is in progress
    if (scene_ && scene_->has_animated_edges())
        scene_->resume_edge_animations();

    // Restore workspace state
    QSettings settings;
    settings.beginGroup("NodeEditor");
    if (settings.contains("zoom")) {
        qreal zoom = settings.value("zoom", 1.0).toDouble();
        canvas_->resetTransform();
        canvas_->scale(zoom, zoom);
    }
    if (settings.contains("scroll_x")) {
        canvas_->horizontalScrollBar()->setValue(settings.value("scroll_x", 0).toInt());
        canvas_->verticalScrollBar()->setValue(settings.value("scroll_y", 0).toInt());
    }
    if (settings.contains("last_workflow_id")) {
        QString last_id = settings.value("last_workflow_id").toString();
        if (!last_id.isEmpty() && current_workflow_id_.isEmpty())
            WorkflowService::instance().load_workflow(last_id);
    }
    settings.endGroup();

    LOG_INFO("NodeEditor", "Node editor shown");
}

void NodeEditorScreen::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    auto_save_timer_->stop();
    if (minimap_)
        minimap_->stop_tracking();
    // Pause edge animations while hidden — no point rendering offscreen
    if (scene_)
        scene_->pause_edge_animations();

    // Save workspace state
    QSettings settings;
    settings.beginGroup("NodeEditor");
    settings.setValue("zoom", canvas_->transform().m11());
    settings.setValue("scroll_x", canvas_->horizontalScrollBar()->value());
    settings.setValue("scroll_y", canvas_->verticalScrollBar()->value());
    if (!current_workflow_id_.isEmpty())
        settings.setValue("last_workflow_id", current_workflow_id_);
    settings.endGroup();

    LOG_INFO("NodeEditor", "Node editor hidden");
}

void NodeEditorScreen::keyPressEvent(QKeyEvent* event) {
    if (event->matches(QKeySequence::Undo)) {
        undo_stack_->undo();
        event->accept();
    } else if (event->matches(QKeySequence::Redo)) {
        undo_stack_->redo();
        event->accept();
    } else if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        // Delete selected nodes
        QStringList ids;
        for (auto* item : scene_->selectedItems()) {
            if (auto* node = dynamic_cast<NodeItem*>(item))
                ids.append(node->node_def().id);
        }
        for (const auto& id : ids)
            scene_->remove_node(id);
        properties_->clear();
        event->accept();
    } else if (event->matches(QKeySequence::SelectAll)) {
        // Ctrl+A — select all nodes
        for (auto* item : scene_->items())
            item->setSelected(true);
        event->accept();
    } else if (event->matches(QKeySequence::Copy)) {
        // Ctrl+C — copy selected nodes to clipboard buffer
        clipboard_nodes_.clear();
        clipboard_edges_.clear();
        QSet<QString> selected_ids;
        for (auto* item : scene_->selectedItems()) {
            if (auto* node = dynamic_cast<NodeItem*>(item)) {
                clipboard_nodes_.append(node->node_def());
                selected_ids.insert(node->node_def().id);
            }
        }
        // Copy edges that connect two selected nodes
        WorkflowDef wf = scene_->serialize();
        for (const auto& ed : wf.edges) {
            if (selected_ids.contains(ed.source_node) && selected_ids.contains(ed.target_node))
                clipboard_edges_.append(ed);
        }
        LOG_INFO("NodeEditor", QString("Copied %1 nodes").arg(clipboard_nodes_.size()));
        event->accept();
    } else if (event->matches(QKeySequence::Paste)) {
        // Ctrl+V — paste nodes with offset and new IDs
        if (clipboard_nodes_.isEmpty()) {
            event->accept();
            return;
        }

        QMap<QString, QString> id_remap;
        for (const auto& nd : clipboard_nodes_) {
            NodeDef copy = nd;
            QString new_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            id_remap.insert(nd.id, new_id);
            copy.id = new_id;
            copy.x += 40;
            copy.y += 40;
            copy.name = nd.name + " (copy)";

            auto& reg = NodeRegistry::instance();
            const auto* td = reg.find(copy.type);
            if (td)
                scene_->add_node(copy, *td);
        }
        for (const auto& ed : clipboard_edges_) {
            EdgeDef copy = ed;
            copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            copy.source_node = id_remap.value(ed.source_node);
            copy.target_node = id_remap.value(ed.target_node);
            if (!copy.source_node.isEmpty() && !copy.target_node.isEmpty())
                scene_->add_edge(copy);
        }
        LOG_INFO("NodeEditor", QString("Pasted %1 nodes").arg(clipboard_nodes_.size()));
        event->accept();
    } else {
        QWidget::keyPressEvent(event);
    }
}

void NodeEditorScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Toolbar ────────────────────────────────────────────────────
    toolbar_ = new NodeEditorToolbar(this);
    root->addWidget(toolbar_);

    // ── Separator ──────────────────────────────────────────────────
    auto* sep = new QFrame(this);
    sep->setFixedHeight(1);
    sep->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BORDER_MED()));
    root->addWidget(sep);

    // ── 3-panel splitter ───────────────────────────────────────────
    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->setHandleWidth(1);
    splitter->setStyleSheet(QString("QSplitter::handle { background: %1; }"
                                    "QSplitter::handle:hover { background: %2; }")
                                .arg(ui::colors::BORDER_MED(), ui::colors::TEXT_SECONDARY()));

    // Left: Node palette
    palette_ = new NodePalette(this);
    splitter->addWidget(palette_);

    // Center: Canvas
    scene_ = new NodeScene(this);
    canvas_ = new NodeCanvas(scene_);
    splitter->addWidget(canvas_);

    // Right: Properties panel
    properties_ = new NodePropertiesPanel(this);
    splitter->addWidget(properties_);

    splitter->setSizes({240, 700, 280});
    splitter->setStretchFactor(0, 0); // palette fixed
    splitter->setStretchFactor(1, 1); // canvas stretches
    splitter->setStretchFactor(2, 0); // properties fixed

    root->addWidget(splitter, 1);

    // ── Execution results panel (bottom drawer) ────────────────────
    results_panel_ = new ExecutionResultsPanel(this);
    root->addWidget(results_panel_);

    // ── MiniMap (bottom-right corner of canvas) ────────────────────
    minimap_ = new MiniMap(scene_, canvas_, canvas_);
    minimap_->move(canvas_->width() - 210, canvas_->height() - 160);
    minimap_->show();
}

void NodeEditorScreen::wire_signals() {
    // ── Canvas: drop from palette ──────────────────────────────────
    connect(canvas_, &NodeCanvas::node_drop_requested, this, &NodeEditorScreen::on_node_drop);

    // ── Scene: selection changed ───────────────────────────────────
    connect(scene_, &NodeScene::node_selection_changed, this, &NodeEditorScreen::on_node_selected);

    // ── Scene: duplicate and execute-from ──────────────────────────
    connect(scene_, &NodeScene::node_duplicate_requested, this, [this](const QString& node_id) {
        auto* item = scene_->find_node(node_id);
        if (!item)
            return;
        NodeDef copy = item->node_def();
        copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        copy.x += 40;
        copy.y += 40;
        copy.name += " (copy)";
        auto& reg = NodeRegistry::instance();
        const auto* td = reg.find(copy.type);
        if (td)
            scene_->add_node(copy, *td);
    });
    connect(scene_, &NodeScene::node_execute_from_requested, this, [this](const QString& node_id) {
        WorkflowDef wf = scene_->serialize();
        if (wf.nodes.isEmpty())
            return;
        wf.name = toolbar_->workflow_name();

        // Reset all node states
        for (auto* item : scene_->node_items())
            item->set_execution_state("idle");

        WorkflowService::instance().execute_from_node(wf, node_id);
    });

    // ── Properties: parameter changes ──────────────────────────────
    connect(properties_, &NodePropertiesPanel::param_changed, this, &NodeEditorScreen::on_param_changed);
    connect(properties_, &NodePropertiesPanel::name_changed, this, &NodeEditorScreen::on_name_changed);
    connect(properties_, &NodePropertiesPanel::delete_requested, this, &NodeEditorScreen::on_delete_node);

    // ── Toolbar actions ────────────────────────────────────────────
    connect(toolbar_, &NodeEditorToolbar::undo_clicked, undo_stack_, &QUndoStack::undo);
    connect(toolbar_, &NodeEditorToolbar::redo_clicked, undo_stack_, &QUndoStack::redo);
    connect(toolbar_, &NodeEditorToolbar::save_clicked, this, &NodeEditorScreen::on_save_workflow);
    connect(toolbar_, &NodeEditorToolbar::load_clicked, this, &NodeEditorScreen::on_load_workflow);
    connect(toolbar_, &NodeEditorToolbar::clear_clicked, this, &NodeEditorScreen::on_clear_workflow);
    connect(toolbar_, &NodeEditorToolbar::import_clicked, this, &NodeEditorScreen::on_import_workflow);
    connect(toolbar_, &NodeEditorToolbar::export_clicked, this, &NodeEditorScreen::on_export_workflow);
    connect(toolbar_, &NodeEditorToolbar::execute_clicked, this, &NodeEditorScreen::on_execute);
    connect(toolbar_, &NodeEditorToolbar::templates_clicked, this, &NodeEditorScreen::on_show_templates);
    connect(toolbar_, &NodeEditorToolbar::deploy_clicked, this, &NodeEditorScreen::on_deploy);

    // ── Undo stack state ───────────────────────────────────────────
    connect(undo_stack_, &QUndoStack::canUndoChanged, toolbar_, &NodeEditorToolbar::set_can_undo);
    connect(undo_stack_, &QUndoStack::canRedoChanged, toolbar_, &NodeEditorToolbar::set_can_redo);

    // ── Scene: deselection → clear properties ──────────────────────
    connect(scene_, &QGraphicsScene::selectionChanged, this, [this]() {
        auto selected = scene_->selectedItems();
        if (selected.isEmpty()) {
            properties_->clear();
        }
    });

    // ── WorkflowService signals ──────────────────────────────────
    auto& svc = WorkflowService::instance();
    connect(&svc, &WorkflowService::workflow_saved, this, [this](const QString& id) {
        current_workflow_id_ = id;
        LOG_INFO("NodeEditor", QString("Workflow saved: %1").arg(id));
    });
    connect(&svc, &WorkflowService::workflow_loaded, this, [this](const WorkflowDef& wf) {
        scene_->deserialize(wf);
        toolbar_->set_workflow_name(wf.name);
        current_workflow_id_ = wf.id;
        properties_->clear();
        LOG_INFO("NodeEditor", QString("Workflow loaded: %1").arg(wf.name));
    });
    connect(&svc, &WorkflowService::workflow_load_failed, this,
            [](const QString& err) { LOG_ERROR("NodeEditor", QString("Load failed: %1").arg(err)); });

    // ── Execution signals ────────────────────────────────────────────
    connect(&svc, &WorkflowService::execution_started, this, [this](const QString& wf_id) {
        results_panel_->set_started(wf_id);
        toolbar_->set_executing(true);
    });
    connect(&svc, &WorkflowService::node_execution_started, this, [this](const QString& node_id) {
        auto* item = scene_->find_node(node_id);
        if (item)
            item->set_execution_state("running");
        scene_->set_edges_animated(node_id, true);
    });
    connect(&svc, &WorkflowService::node_execution_completed, this,
            [this](const QString& node_id, const NodeExecutionResult& result) {
                auto* item = scene_->find_node(node_id);
                if (item)
                    item->set_execution_state(result.success ? "completed" : "error");
                scene_->set_edges_animated(node_id, false);
                results_panel_->add_node_result(result);
            });
    connect(&svc, &WorkflowService::execution_finished, this, [this](const WorkflowExecutionResult& result) {
        scene_->stop_all_edge_animations();
        results_panel_->set_finished(result);
        toolbar_->set_executing(false);
        QString msg = result.success ? QString("Execution completed in %1ms").arg(result.total_duration_ms)
                                     : QString("Execution failed: %1").arg(result.error);
        LOG_INFO("NodeEditor", msg);
    });
}

// ── Action handlers ────────────────────────────────────────────────────

void NodeEditorScreen::on_node_drop(const QString& type_id, const QPointF& scene_pos) {
    auto& registry = NodeRegistry::instance();
    const auto* type_def = registry.find(type_id);
    if (!type_def) {
        LOG_WARN("NodeEditor", QString("Unknown node type for drop: %1").arg(type_id));
        return;
    }

    NodeDef def;
    def.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    def.type = type_id;
    def.name = type_def->display_name;
    def.type_version = type_def->version;
    def.x = scene_pos.x();
    def.y = scene_pos.y();

    // Set default parameter values
    for (const auto& param : type_def->parameters) {
        if (!param.default_value.isUndefined() && !param.default_value.isNull())
            def.parameters[param.key] = param.default_value;
    }

    scene_->add_node(def, *type_def);
}

void NodeEditorScreen::on_node_selected(const QString& node_id) {
    auto* node_item = scene_->find_node(node_id);
    if (!node_item) {
        properties_->clear();
        return;
    }

    auto& registry = NodeRegistry::instance();
    const auto* type_def = registry.find(node_item->node_def().type);

    properties_->show_properties(&node_item->node_def(), type_def);
}

void NodeEditorScreen::on_param_changed(const QString& node_id, const QString& key, QJsonValue value) {
    auto* node_item = scene_->find_node(node_id);
    if (node_item) {
        node_item->set_parameter(key, value);
    }
}

void NodeEditorScreen::on_name_changed(const QString& node_id, const QString& new_name) {
    auto* node_item = scene_->find_node(node_id);
    if (node_item) {
        node_item->set_name(new_name);
    }
}

void NodeEditorScreen::on_delete_node(const QString& node_id) {
    scene_->remove_node(node_id);
    properties_->clear();
}

void NodeEditorScreen::on_clear_workflow() {
    auto result = QMessageBox::question(this, "Clear Workflow", "Are you sure you want to clear all nodes and edges?",
                                        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (result == QMessageBox::Yes) {
        scene_->clear_all();
        properties_->clear();
        LOG_INFO("NodeEditor", "Workflow cleared");
    }
}

void NodeEditorScreen::on_import_workflow() {
    QString path = QFileDialog::getOpenFileName(this, "Import Workflow", {}, "JSON Files (*.json);;All Files (*)");
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        LOG_ERROR("NodeEditor", QString("Failed to open file: %1").arg(path));
        return;
    }

    QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (doc.isNull() || !doc.isObject()) {
        LOG_ERROR("NodeEditor", "Invalid JSON workflow file");
        return;
    }

    // Parse workflow from JSON
    QJsonObject obj = doc.object();
    WorkflowDef wf;
    wf.id = obj.value("id").toString(QUuid::createUuid().toString(QUuid::WithoutBraces));
    wf.name = obj.value("name").toString("Imported Workflow");
    wf.description = obj.value("description").toString();

    for (const auto& nv : obj.value("nodes").toArray()) {
        QJsonObject no = nv.toObject();
        NodeDef nd;
        nd.id = no.value("id").toString();
        nd.type = no.value("type").toString();
        nd.name = no.value("name").toString();
        nd.type_version = no.value("typeVersion").toInt(1);
        nd.x = no.value("position").toObject().value("x").toDouble();
        nd.y = no.value("position").toObject().value("y").toDouble();
        nd.parameters = no.value("parameters").toObject();
        nd.disabled = no.value("disabled").toBool();
        nd.continue_on_fail = no.value("continueOnFail").toBool();
        wf.nodes.append(nd);
    }

    for (const auto& ev : obj.value("edges").toArray()) {
        QJsonObject eo = ev.toObject();
        EdgeDef ed;
        ed.id = eo.value("id").toString();
        ed.source_node = eo.value("source").toString();
        ed.target_node = eo.value("target").toString();
        ed.source_port = eo.value("sourceHandle").toString();
        ed.target_port = eo.value("targetHandle").toString();
        wf.edges.append(ed);
    }

    scene_->deserialize(wf);
    toolbar_->set_workflow_name(wf.name);
    LOG_INFO("NodeEditor", QString("Imported workflow: %1").arg(wf.name));
}

void NodeEditorScreen::on_export_workflow() {
    QString path =
        QFileDialog::getSaveFileName(this, "Export Workflow", "workflow.json", "JSON Files (*.json);;All Files (*)");
    if (path.isEmpty())
        return;

    WorkflowDef wf = scene_->serialize();
    wf.name = toolbar_->workflow_name();

    QJsonObject obj;
    obj["id"] = wf.id;
    obj["name"] = wf.name;
    obj["description"] = wf.description;

    QJsonArray nodes_arr;
    for (const auto& nd : wf.nodes) {
        QJsonObject no;
        no["id"] = nd.id;
        no["type"] = nd.type;
        no["name"] = nd.name;
        no["typeVersion"] = nd.type_version;
        no["position"] = QJsonObject{{"x", nd.x}, {"y", nd.y}};
        no["parameters"] = nd.parameters;
        no["disabled"] = nd.disabled;
        no["continueOnFail"] = nd.continue_on_fail;
        nodes_arr.append(no);
    }
    obj["nodes"] = nodes_arr;

    QJsonArray edges_arr;
    for (const auto& ed : wf.edges) {
        QJsonObject eo;
        eo["id"] = ed.id;
        eo["source"] = ed.source_node;
        eo["target"] = ed.target_node;
        eo["sourceHandle"] = ed.source_port;
        eo["targetHandle"] = ed.target_port;
        edges_arr.append(eo);
    }
    obj["edges"] = edges_arr;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        LOG_ERROR("NodeEditor", QString("Failed to write file: %1").arg(path));
        return;
    }

    file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    LOG_INFO("NodeEditor", QString("Exported workflow to: %1").arg(path));
}

void NodeEditorScreen::on_save_workflow() {
    WorkflowDef wf = scene_->serialize();
    if (current_workflow_id_.isEmpty())
        current_workflow_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    wf.id = current_workflow_id_;
    wf.name = toolbar_->workflow_name();
    WorkflowService::instance().save_workflow(wf);
    ScreenStateManager::instance().notify_changed(this);
}

void NodeEditorScreen::on_load_workflow() {
    // Request workflow list, then show picker when signal arrives
    auto& svc = WorkflowService::instance();

    // One-shot connection for the list response
    auto* conn = new QMetaObject::Connection;
    *conn =
        connect(&svc, &WorkflowService::workflows_listed, this, [this, conn](const QVector<WorkflowDef>& workflows) {
            disconnect(*conn);
            delete conn;

            if (workflows.isEmpty()) {
                QMessageBox::information(this, "Load Workflow", "No saved workflows found.");
                return;
            }

            // Build a simple picker dialog
            QStringList items;
            for (const auto& wf : workflows)
                items << QString("%1  (%2)").arg(wf.name, wf.updated_at);

            bool ok = false;
            QString chosen = QInputDialog::getItem(this, "Load Workflow", "Select a workflow:", items, 0, false, &ok);
            if (!ok)
                return;

            int idx = items.indexOf(chosen);
            if (idx >= 0 && idx < workflows.size())
                WorkflowService::instance().load_workflow(workflows[idx].id);
        });

    svc.list_workflows();
}

void NodeEditorScreen::on_auto_save() {
    if (scene_->node_items().isEmpty())
        return; // nothing to save

    WorkflowDef wf = scene_->serialize();
    if (current_workflow_id_.isEmpty())
        current_workflow_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    wf.id = current_workflow_id_;
    wf.name = toolbar_->workflow_name();
    WorkflowService::instance().save_workflow(wf);
    LOG_DEBUG("NodeEditor", "Auto-saved workflow");
}

void NodeEditorScreen::on_execute() {
    if (WorkflowService::instance().is_executing()) {
        WorkflowService::instance().stop_execution();
        LOG_INFO("NodeEditor", "Execution stopped by user");
        return;
    }

    WorkflowDef wf = scene_->serialize();
    if (wf.nodes.isEmpty()) {
        LOG_WARN("NodeEditor", "No nodes to execute");
        return;
    }

    wf.name = toolbar_->workflow_name();
    if (!scene_->missing_types().isEmpty()) {
        WorkflowExecutionResult refused;
        refused.workflow_id = wf.id;
        refused.success = false;
        refused.error = tr("Not run: this workflow has node types this version does not have (%1). "
                           "They are not on the canvas, so what followed them would start with no input.")
                            .arg(scene_->missing_types().join(QStringLiteral(", ")));
        results_panel_->set_started(wf.id);
        results_panel_->set_finished(refused);
        return;
    }

    // Reset all node states to idle before execution
    for (auto* item : scene_->node_items())
        item->set_execution_state("idle");

    WorkflowService::instance().execute_workflow(wf);
}

void NodeEditorScreen::on_show_templates() {
    // Every template runs as it comes (orders go to the paper account). They were 15; 9 used node
    // types that do not exist, settings their nodes never read, or retired nodes.
    QStringList templates = {
        "1. Hello World — Trigger → Set Variable → Display",
        "2. Quote Lookup — three quotes side by side",
        "3. Indicator Snapshot — a year of AAPL with every Technicals indicator",
        "4. Economic Dashboard — GDP, CPI and unemployment from FRED",
        "5. Price Alert Trade — buy AAPL above $200 while NYSE is open (paper)",
        "6. RSI Mean Reversion — buy TSLA when RSI(14) < 30, size-checked (paper)",
        "7. Pre-Trade Checks — an order passes hours and size limits first (paper)",
        "8. News Headlines — the latest AAPL stories",
        "9. Export Prices — a year of SPY to a CSV file in your home folder",
    };

    bool ok = false;
    QString chosen = QInputDialog::getItem(this, "Workflow Templates", "Select a template:", templates, 0, false, &ok);
    if (!ok)
        return;

    int idx = templates.indexOf(chosen);
    scene_->clear_all();
    properties_->clear();
    auto& reg = NodeRegistry::instance();

    auto make_node = [&](const QString& type, const QString& name, double x, double y) -> NodeDef {
        NodeDef nd;
        nd.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        nd.type = type;
        nd.name = name;
        nd.x = x;
        nd.y = y;
        const auto* td = reg.find(type);
        if (td) {
            nd.type_version = td->version;
            for (const auto& p : td->parameters) {
                if (!p.default_value.isUndefined() && !p.default_value.isNull())
                    nd.parameters[p.key] = p.default_value;
            }
            scene_->add_node(nd, *td);
        }
        return nd;
    };

    auto make_edge = [&](const QString& src_id, const QString& src_port, const QString& tgt_id,
                         const QString& tgt_port) {
        EdgeDef ed;
        ed.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        ed.source_node = src_id;
        ed.target_node = tgt_id;
        ed.source_port = src_port;
        ed.target_port = tgt_port;
        scene_->add_edge(ed);
    };

    // Helper to set params on a node after creation
    auto set_param = [&](NodeDef& nd, const QString& key, const QJsonValue& val) {
        nd.parameters[key] = val;
        auto* item = scene_->find_node(nd.id);
        if (item)
            item->set_parameter(key, val);
    };

    if (idx == 0) {
        // ── 1. Hello World ─────────────────────────────────────────
        auto n1 = make_node("trigger.manual", "Start", 100, 200);
        auto n2 = make_node("core.set", "Set Greeting", 400, 200);
        set_param(n2, "key", "message");
        set_param(n2, "value", "Hello, World!");
        auto n3 = make_node("output.results_display", "Show Result", 700, 200);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n2.id, "output_main", n3.id, "input_0");
        toolbar_->set_workflow_name("Hello World");
    } else if (idx == 1) {
        // ── 2. Quote Lookup ────────────────────────────────────────
        auto n1 = make_node("trigger.manual", "Start", 100, 250);
        auto n2 = make_node("market.get_quote", "AAPL Quote", 400, 100);
        set_param(n2, "symbol", "AAPL");
        auto n3 = make_node("market.get_quote", "MSFT Quote", 400, 250);
        set_param(n3, "symbol", "MSFT");
        auto n4 = make_node("market.get_quote", "GOOGL Quote", 400, 400);
        set_param(n4, "symbol", "GOOGL");
        auto n5 = make_node("control.merge", "List Quotes", 700, 250);
        auto n6 = make_node("output.results_display", "All Quotes", 1000, 250);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n1.id, "output_main", n3.id, "input_0");
        make_edge(n1.id, "output_main", n4.id, "input_0");
        make_edge(n2.id, "output_main", n5.id, "input_0");
        make_edge(n3.id, "output_main", n5.id, "input_1");
        make_edge(n4.id, "output_main", n5.id, "input_2");
        make_edge(n5.id, "output_main", n6.id, "input_0");
        toolbar_->set_workflow_name("Quote Lookup");
    } else if (idx == 2) {
        // ── 3. Indicator Snapshot ──────────────────────────────────
        auto n1 = make_node("trigger.manual", "Start", 100, 200);
        auto n2 = make_node("market.get_historical", "AAPL, 1 year", 400, 200);
        set_param(n2, "symbol", "AAPL");
        set_param(n2, "period", "1y");
        auto n3 = make_node("analytics.technical_indicators", "Indicators", 700, 200);
        auto n4 = make_node("output.results_display", "Bars + Indicators", 1000, 200);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n2.id, "output_main", n3.id, "input_0");
        make_edge(n3.id, "output_main", n4.id, "input_0");
        toolbar_->set_workflow_name("Indicator Snapshot");
    } else if (idx == 3) {
        // ── 4. Economic Dashboard ──────────────────────────────────
        auto n1 = make_node("trigger.manual", "Start", 100, 250);
        auto n2 = make_node("market.get_economics", "Real GDP", 400, 100);
        set_param(n2, "preset", "GDPC1");
        auto n3 = make_node("market.get_economics", "CPI", 400, 250);
        set_param(n3, "preset", "CPIAUCSL");
        auto n4 = make_node("market.get_economics", "Unemployment", 400, 400);
        set_param(n4, "preset", "UNRATE");
        auto n5 = make_node("control.merge", "List Series", 700, 250);
        auto n6 = make_node("output.results_display", "Econ Dashboard", 1000, 250);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n1.id, "output_main", n3.id, "input_0");
        make_edge(n1.id, "output_main", n4.id, "input_0");
        make_edge(n2.id, "output_main", n5.id, "input_0");
        make_edge(n3.id, "output_main", n5.id, "input_1");
        make_edge(n4.id, "output_main", n5.id, "input_2");
        make_edge(n5.id, "output_main", n6.id, "input_0");
        toolbar_->set_workflow_name("Economic Dashboard");
    } else if (idx == 4) {
        // ── 5. Price Alert Trade ───────────────────────────────────
        // The alert fetches a real quote and fires only when AAPL is above $200; the order then
        // waits on NYSE's own trading hours.
        auto n1 = make_node("trigger.price_alert", "AAPL > $200", 100, 200);
        set_param(n1, "symbol", "AAPL");
        set_param(n1, "condition", "above");
        set_param(n1, "price", 200.0);
        auto n2 = make_node("safety.trading_hours", "NYSE Open?", 400, 200);
        set_param(n2, "exchange", "NYSE");
        auto n3 = make_node("trading.place_order", "Buy 10 AAPL", 700, 100);
        set_param(n3, "symbol", "AAPL");
        set_param(n3, "side", "buy");
        set_param(n3, "quantity", 10);
        set_param(n3, "broker", "paper");
        auto n4 = make_node("output.results_display", "Order Result", 1000, 100);
        auto n5 = make_node("output.results_display", "Market Closed", 700, 350);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n2.id, "output_open", n3.id, "input_0");
        make_edge(n2.id, "output_closed", n5.id, "input_0");
        make_edge(n3.id, "output_main", n4.id, "input_0");
        toolbar_->set_workflow_name("Price Alert Trade");
    } else if (idx == 5) {
        // ── 6. RSI Mean Reversion ──────────────────────────────────
        // History → indicators → is the latest RSI under 30? → build the order (price from the last
        // close, 5 shares) → size limits → paper order. Every value flows in with {{$input…}}.
        auto n1 = make_node("trigger.manual", "Start", 100, 250);
        auto n2 = make_node("market.get_historical", "TSLA, 6 months", 350, 250);
        set_param(n2, "symbol", "TSLA");
        set_param(n2, "period", "6mo");
        auto n3 = make_node("analytics.technical_indicators", "Indicators", 600, 250);
        auto n4 = make_node("control.if_else", "RSI < 30?", 850, 250);
        set_param(n4, "condition", "$input.last.rsi < 30");
        auto n5 = make_node("core.set", "Price = last close", 1100, 100);
        set_param(n5, "key", "price");
        set_param(n5, "value", "{{$input.value.last.close}}");
        auto n6 = make_node("core.set", "Quantity = 5", 1350, 100);
        set_param(n6, "key", "quantity");
        set_param(n6, "value", 5);
        auto n7 = make_node("safety.position_size_limit", "Size Limits", 1600, 100);
        set_param(n7, "max_shares", 50);
        set_param(n7, "max_value", 10000);
        auto n8 = make_node("trading.place_order", "Buy TSLA", 1850, 100);
        set_param(n8, "symbol", "TSLA");
        set_param(n8, "side", "buy");
        set_param(n8, "quantity", "{{$input.quantity}}");
        set_param(n8, "broker", "paper");
        auto n9 = make_node("output.results_display", "Order", 2100, 100);
        auto n10 = make_node("output.results_display", "Not Oversold", 1100, 400);
        auto n11 = make_node("output.results_display", "Too Big", 1850, 300);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n2.id, "output_main", n3.id, "input_0");
        make_edge(n3.id, "output_main", n4.id, "input_0");
        make_edge(n4.id, "output_true", n5.id, "input_0");
        make_edge(n4.id, "output_false", n10.id, "input_0");
        make_edge(n5.id, "output_main", n6.id, "input_0");
        make_edge(n6.id, "output_main", n7.id, "input_0");
        make_edge(n7.id, "output_pass", n8.id, "input_0");
        make_edge(n7.id, "output_fail", n11.id, "input_0");
        make_edge(n8.id, "output_main", n9.id, "input_0");
        toolbar_->set_workflow_name("RSI Mean Reversion");
    } else if (idx == 6) {
        // ── 7. Pre-Trade Checks ────────────────────────────────────
        // The order (symbol, quantity) and a live quote (price) merge into one record, which must
        // pass NYSE hours and the size limits before it is placed.
        auto n1 = make_node("trigger.manual", "New Order", 100, 250);
        auto n2 = make_node("core.set", "Symbol = AAPL", 350, 250);
        set_param(n2, "key", "symbol");
        set_param(n2, "value", "AAPL");
        auto n3 = make_node("core.set", "Quantity = 10", 600, 250);
        set_param(n3, "key", "quantity");
        set_param(n3, "value", 10);
        auto n4 = make_node("market.get_quote", "Quote", 850, 400);
        set_param(n4, "symbol", "{{$input.symbol}}");
        auto n5 = make_node("control.merge", "Order + Quote", 1100, 250);
        set_param(n5, "mode", "merge_by_key");
        auto n6 = make_node("safety.trading_hours", "NYSE Open?", 1350, 250);
        set_param(n6, "exchange", "NYSE");
        auto n7 = make_node("safety.position_size_limit", "Size Limits", 1600, 150);
        set_param(n7, "max_shares", 100);
        set_param(n7, "max_value", 5000);
        auto n8 = make_node("trading.place_order", "Place Order", 1850, 150);
        set_param(n8, "symbol", "{{$input.symbol}}");
        set_param(n8, "side", "buy");
        set_param(n8, "quantity", "{{$input.quantity}}");
        set_param(n8, "broker", "paper");
        auto n9 = make_node("output.results_display", "Placed", 2100, 150);
        auto n10 = make_node("output.results_display", "Rejected: size", 1850, 350);
        auto n11 = make_node("output.results_display", "Rejected: closed", 1600, 400);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n2.id, "output_main", n3.id, "input_0");
        make_edge(n3.id, "output_main", n4.id, "input_0");
        make_edge(n3.id, "output_main", n5.id, "input_0");
        make_edge(n4.id, "output_main", n5.id, "input_1");
        make_edge(n5.id, "output_main", n6.id, "input_0");
        make_edge(n6.id, "output_open", n7.id, "input_0");
        make_edge(n6.id, "output_closed", n11.id, "input_0");
        make_edge(n7.id, "output_pass", n8.id, "input_0");
        make_edge(n7.id, "output_fail", n10.id, "input_0");
        make_edge(n8.id, "output_main", n9.id, "input_0");
        toolbar_->set_workflow_name("Pre-Trade Checks");
    } else if (idx == 7) {
        // ── 8. News Headlines ──────────────────────────────────────
        auto n1 = make_node("trigger.manual", "Start", 100, 200);
        auto n2 = make_node("market.get_news", "AAPL News", 400, 200);
        set_param(n2, "symbol", "AAPL");
        set_param(n2, "limit", 10);
        auto n3 = make_node("output.results_display", "Headlines", 700, 200);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n2.id, "output_main", n3.id, "input_0");
        toolbar_->set_workflow_name("News Headlines");
    } else if (idx == 8) {
        // ── 9. Export Prices ───────────────────────────────────────
        auto n1 = make_node("trigger.manual", "Start", 100, 200);
        auto n2 = make_node("market.get_historical", "SPY, 1 year", 400, 200);
        set_param(n2, "symbol", "SPY");
        set_param(n2, "period", "1y");
        auto n3 = make_node("file.convert", "Write CSV", 700, 200);
        set_param(n3, "format", "csv");
        set_param(n3, "path", QDir(QDir::homePath()).filePath("finterm-spy-1y.csv"));
        auto n4 = make_node("output.results_display", "File Written", 1000, 200);
        make_edge(n1.id, "output_main", n2.id, "input_0");
        make_edge(n2.id, "output_main", n3.id, "input_0");
        make_edge(n3.id, "output_main", n4.id, "input_0");
        toolbar_->set_workflow_name("Export Prices");
    }

    current_workflow_id_.clear();
    LOG_INFO("NodeEditor", QString("Loaded template: %1").arg(chosen));
}

void NodeEditorScreen::on_deploy() {
    DeployDialog dlg(toolbar_->workflow_name(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    WorkflowDef wf = scene_->serialize();
    if (current_workflow_id_.isEmpty())
        current_workflow_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    wf.id = current_workflow_id_;
    wf.name = dlg.workflow_name();
    wf.description = dlg.workflow_description();
    wf.status = dlg.is_deploy() ? WorkflowStatus::Idle : WorkflowStatus::Draft;

    toolbar_->set_workflow_name(wf.name);
    WorkflowService::instance().save_workflow(wf);

    if (dlg.is_deploy()) {
        LOG_INFO("NodeEditor", QString("Deployed workflow: %1").arg(wf.name));
        // Auto-execute after deploy
        on_execute();
    } else {
        LOG_INFO("NodeEditor", QString("Saved draft: %1").arg(wf.name));
    }
}

// ── IStatefulScreen ───────────────────────────────────────────────────────────

QVariantMap NodeEditorScreen::save_state() const {
    return {{"workflow_id", current_workflow_id_}};
}

void NodeEditorScreen::restore_state(const QVariantMap& state) {
    const QString wf_id = state.value("workflow_id").toString();
    if (wf_id.isEmpty())
        return;

    // wire_signals() already connected workflow_loaded → scene_->deserialize().
    // Just trigger the load — the existing handler in wire_signals() does the rest.
    current_workflow_id_ = wf_id;
    WorkflowService::instance().load_workflow(wf_id);
}

} // namespace finterm::workflow
