// SPDX-License-Identifier: BSD-3-Clause
#include "amgeneratedmodel.h"
#include "decalpreview.h"
#include "floatingpanelcommand.h"
#include "iocommand.h"
#include "menubarcommandids.h"
#include "pane.h"
#include "primitivelibrary.h"
#include "tapp.h"
#include "texception.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzfolders.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <stdexcept>

namespace {
constexpr int MaxReferences = 8;
constexpr int MaxImageSide  = 1024;
constexpr int MaxReplyBytes = 4 * 1024 * 1024;
constexpr auto ApiEndpoint  = "https://api.openai.com/v1/responses";
constexpr auto DefaultModel = "gpt-6.2-sol";
constexpr auto DefaultPrompt =
    "Create a low-patch-count Animation:Master spline model of the subject in "
    "these concept drawings. Preserve the main proportions, silhouette, and "
    "colors. Infer the unseen sides and use broad smooth patches, peaked "
    "corners where needed, and the fewest control points that faithfully "
    "describe the form. Treat multiple drawings as reference views of one "
    "subject, not separate models.";

QString tr(const char *s) {
  return QCoreApplication::translate("ChatGPTModelPanel", s);
}

struct Reference {
  QString name;
  QByteArray png;
};

QString uniqueModel(const QString &name, const std::string &bytes) {
  const QDir directory(PrimitiveLibrary::modelsFolder());
  if (!directory.isAbsolute() || !QDir().mkpath(directory.path()))
    throw std::runtime_error("Cannot create the 3D models library directory.");
  QString safe = name;
  safe.replace(QRegularExpression("[^a-zA-Z0-9_-]"), "_");
  safe = safe.left(60);
  if (safe.isEmpty()) safe = "Generated";
  // Keep the temporary and final files on the same filesystem. rename never
  // replaces an existing file; a failed save cannot publish partial MDL bytes.
  QTemporaryFile temp(directory.filePath(safe + "-XXXXXX.tmp"));
  if (!temp.open() ||
      temp.write(bytes.data(), qint64(bytes.size())) != qint64(bytes.size()) ||
      !temp.flush())
    throw std::runtime_error("Cannot write the model to the 3D library.");
  const QString destination =
      temp.fileName().left(temp.fileName().size() - 4) + ".mdl";
  temp.close();
  if (!temp.rename(destination))
    throw std::runtime_error("Cannot finalize the model in the 3D library.");
  temp.setAutoRemove(false);
  return destination;
}

class ChatGPTModelPanel final : public QWidget {
  QComboBox *m_scope;
  QLabel *m_source;
  QListWidget *m_previews;
  QLineEdit *m_model, *m_keyPath, *m_name;
  QPlainTextEdit *m_prompt;
  QSpinBox *m_patchLimit;
  QCheckBox *m_load;
  QPushButton *m_capture, *m_generate, *m_cancel, *m_export, *m_import,
      *m_loadSaved, *m_test, *m_saveRejected;
  QByteArray m_rejected;
  QLabel *m_status;
  QNetworkAccessManager *m_network;
  QNetworkReply *m_reply = nullptr;
  QTimer *m_timeout;
  QByteArray m_response;
  QString m_abortReason, m_savedPath, m_outputName;
  std::vector<Reference> m_references;
  QString m_levelName;
  bool m_contextChanged = true, m_autoLoad = false;
  int m_sourceRow = 0, m_requestLimit = 0;

  void status(const QString &message) { m_status->setText(message); }

  void setBusy(bool busy) {
    m_test->setEnabled(!busy);
    m_saveRejected->setVisible(!m_rejected.isEmpty());
    m_saveRejected->setEnabled(!busy);
    m_capture->setEnabled(!busy);
    m_scope->setEnabled(!busy);
    m_generate->setEnabled(!busy && !m_references.empty());
    m_export->setEnabled(!busy && !m_references.empty());
    m_import->setEnabled(!busy);
    m_cancel->setEnabled(busy);
    m_loadSaved->setEnabled(!busy && !m_savedPath.isEmpty());
    m_model->setEnabled(!busy);
    m_prompt->setReadOnly(busy);
    m_patchLimit->setEnabled(!busy);
    m_name->setEnabled(!busy);
    m_load->setEnabled(!busy);
  }

  QString prompt() const {
    return tr("Maximum allowed patch count: %1. Do not exceed it.\n\n")
               .arg(m_patchLimit->value()) +
           QString::fromUtf8(otam::generatedModelInstructions()) + "\n\n" +
           tr("Artist's request:") + "\n" + m_prompt->toPlainText() + "\n\n" +
           tr("Reference PNGs in order (vector drawings individually fitted; "
              "use proportions, not absolute pixel size):") +
           "\n" + [&] {
             QString labels;
             for (const auto &r : m_references) labels += r.name + "\n";
             return labels;
           }();
  }

  void capture() {
    m_references.clear();
    m_previews->clear();
    m_contextChanged = true;
    auto *app        = TApp::instance();
    auto *level      = app->getCurrentLevel()->getSimpleLevel();
    auto *frame      = app->getCurrentFrame();
    try {
      if (!level || frame->isPlaying() ||
          (level->getType() != OVL_XSHLEVEL &&
           level->getType() != TZP_XSHLEVEL &&
           level->getType() != PLI_XSHLEVEL &&
           level->getType() != SVG_XSHLEVEL &&
           level->getType() != TZI_XSHLEVEL))
        throw std::runtime_error(
            "Select a raster, Toonz raster, vector or SVG level and stop "
            "playback.");
      auto fids = level->getFids();
      if (fids.empty())
        throw std::runtime_error("The selected level has no drawings.");
      const auto total = fids.size();
      if (m_scope->currentIndex() == 0) {
        TFrameId fid;
        if (frame->isEditingLevel()) {
          fid = frame->getFid();
        } else {
          const auto col    = app->getCurrentColumn()->getColumnIndex();
          const auto *sheet = app->getCurrentXsheet()->getXsheet();
          if (col < 0 || !sheet || frame->getFrame() < 0)
            throw std::runtime_error(
                "Select an exposed drawing or switch to level editing.");
          const auto cell = sheet->getCell(frame->getFrame(), col);
          if (cell.getSimpleLevel() != level)
            throw std::runtime_error(
                "Select an exposed drawing from the source level.");
          fid = cell.getFrameId();
        }
        if (!level->isFid(fid))
          throw std::runtime_error("No drawing at the current frame.");
        fids = {fid};
      } else if (fids.size() > MaxReferences) {
        std::vector<TFrameId> sampled;
        for (int i = 0; i < MaxReferences; ++i)
          sampled.push_back(fids[i * (fids.size() - 1) / (MaxReferences - 1)]);
        fids = std::move(sampled);
      }
      std::vector<Reference> refs;
      for (const auto &fid : fids) {
        auto art = DecalPreview::referenceDrawing(
            *level, fid, QSize(MaxImageSide, MaxImageSide));
        if (art.isNull())
          throw std::runtime_error(
              "Could not render one of the reference drawings.");
        // White background keeps line art legible on the receiving service.
        QImage flat(art.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        QPainter painter(&flat);
        painter.drawImage(0, 0, art);
        painter.end();
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !flat.save(&buffer, "PNG"))
          throw std::runtime_error("Could not encode the reference image.");
        QString frameLabel = QString::number(fid.getNumber()) + fid.getLetter();
        frameLabel.replace(QRegularExpression("[^a-zA-Z0-9_-]"), "_");
        const auto file = QString("reference_%1_%2.png")
                              .arg(int(refs.size() + 1), 2, 10, QChar('0'))
                              .arg(frameLabel);
        refs.push_back({file, png});
      }
      m_levelName = QString::fromStdWString(level->getName());
      m_name->setText(m_levelName + "_Model");
      m_source->setText(tr("%1 — %2 reference(s) captured from %3 drawing(s)")
                            .arg(m_levelName)
                            .arg(int(refs.size()))
                            .arg(int(total)));
      for (const auto &r : refs) {
        QPixmap icon;
        icon.loadFromData(r.png, "PNG");
        m_previews->addItem(new QListWidgetItem(QIcon(icon), r.name));
      }
      m_references = std::move(refs);
      m_sourceRow =
          frame->isEditingScene() ? std::max(0, frame->getFrame()) : 0;
      m_contextChanged = !PrimitiveLibrary::canLoadModel();
      status(
          tr("Review the captured images before sending or exporting them."));
    } catch (const TException &e) {
      status(QString::fromStdWString(e.getMessage()));
      m_source->setText(tr("No source captured."));
    } catch (const std::exception &e) {
      status(QString::fromUtf8(e.what()));
      m_source->setText(tr("No source captured."));
    }
    setBusy(false);
  }

  QByteArray readKey() {
    const QString path = m_keyPath->text().trimmed();
    QByteArray key;
    if (path.isEmpty()) {
      key = qgetenv("OPENAI_API_KEY").trimmed();
    } else {
      QFile file(path);
      if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) ||
          file.size() > 4096)
        throw std::runtime_error("Cannot read the selected API key text file.");
      key = file.read(4097).trimmed();
    }
    if (key.isEmpty() || key.size() > 4096 ||
        std::any_of(key.begin(), key.end(),
                    [](char c) { return c <= 32 || c >= 127; }))
      throw std::runtime_error(
          "Provide a valid OpenAI API key in api_key.txt or OPENAI_API_KEY.");
    if (!path.isEmpty() && QFileInfo(path).isFile())
      QSettings().setValue("ChatGPTModelPanel/keyFile",
                           QFileInfo(path).absoluteFilePath());
    return key;
  }

  void abort(const QString &reason) {
    if (!m_reply) return;
    m_abortReason = reason;
    m_reply->abort();
  }

  void acceptModel(const QByteArray &bytes, const QString &name, int limit,
                   bool expose, int row) {
    const auto valid = otam::validateGeneratedModel(bytes.toStdString(), limit);
    m_savedPath      = uniqueModel(name, valid.source);
    QString result   = tr("Saved %1 (%2 patches, %3 CP occurrences).")
                         .arg(m_savedPath)
                         .arg(int(valid.patches))
                         .arg(int(valid.controlPoints));
    if (expose) {
      if (m_contextChanged || !PrimitiveLibrary::canLoadModel()) {
        result += "\n" + tr("Scene/Xsheet changed or is unavailable. Use Load "
                            "Saved Model when ready.");
      } else {
        try {
          if (PrimitiveLibrary::loadModel(m_savedPath, row))
            result += "\n" + tr("Loaded into a new Xsheet column.");
          else
            result += "\n" + tr("Saved, but loading into the Xsheet failed.");
        } catch (...) {
          result += "\n" + tr("Saved, but loading into the Xsheet failed.");
        }
      }
    }
    status(result);
  }

  void finish() {
    auto *reply = m_reply;
    m_reply     = nullptr;
    m_timeout->stop();
    if (m_response.size() + reply->bytesAvailable() > MaxReplyBytes)
      m_abortReason = tr("The API response exceeded the size limit.");
    if (m_abortReason.isEmpty()) m_response += reply->readAll();
    const auto http =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto error = reply->error();
    reply->deleteLater();
    try {
      if (!m_abortReason.isEmpty()) {
        status(m_abortReason);
      } else if (error != QNetworkReply::NoError || http != 200) {
        // Do not surface raw API responses, which can include request details.
        status(http == 401 || http == 403 ? tr("Authentication failed. Check "
                                               "your API key and model access.")
               : http == 429 ? tr("API usage limit reached. Check your quota, "
                                  "billing or rate limit.")
               : http ? tr("OpenAI API request failed (HTTP %1). Check model "
                           "availability and settings.")
                            .arg(http)
                      : tr("Network request failed. Check your internet "
                           "connection and TLS configuration."));
      } else {
        const auto object = QJsonDocument::fromJson(m_response).object();
        if (object.value("status").toString() != "completed")
          throw std::runtime_error(
              "Model generation did not complete. No file was saved.");
        QByteArray text;
        for (const auto &item : object.value("output").toArray()) {
          if (item.toObject().value("type").toString() != "message") continue;
          for (const auto &part : item.toObject().value("content").toArray())
            if (part.toObject().value("type").toString() == "output_text")
              text += part.toObject().value("text").toString().toUtf8();
        }
        if (text.isEmpty())
          throw std::runtime_error("The response contained no model text.");
        // Retain only the model text, never HTTP headers or error bodies.
        m_rejected = text;
        acceptModel(text, m_outputName, m_requestLimit, m_autoLoad,
                    m_sourceRow);
        m_rejected.clear();
      }
    } catch (const std::exception &e) {
      status(tr("Model rejected: %1").arg(QString::fromUtf8(e.what())));
    } catch (...) {
      status(tr("Model could not be saved."));
    }
    m_response.clear();
    setBusy(false);
  }

  void generate() {
    if (m_references.empty() || m_reply) return;
    try {
      if (m_prompt->toPlainText().trimmed().isEmpty() ||
          m_model->text().trimmed().isEmpty())
        throw std::runtime_error(
            "Enter a prompt and a vision-capable OpenAI API model.");
      if (m_prompt->toPlainText().size() > 16000)
        throw std::runtime_error("Prompt is too long.");
      auto key = readKey();
      if (QMessageBox::question(
              this, tr("Send Reference Images to OpenAI"),
              tr("Send the %1 displayed reference image(s) and the prompt to "
                 "OpenAI? API usage may incur charges.")
                  .arg(int(m_references.size()))) != QMessageBox::Yes)
        return;
      QJsonArray content{
          QJsonObject{{"type", "input_text"}, {"text", prompt()}}};
      for (const auto &r : m_references) {
        content.append(QJsonObject{
            {"type", "input_image"},
            {"image_url", QString("data:image/png;base64,") +
                              QString::fromLatin1(r.png.toBase64())}});
      }
      const QJsonObject payload{
          {"model", m_model->text().trimmed()},
          {"store", false},
          {"max_output_tokens", 16000},
          {"input",
           QJsonArray{QJsonObject{{"role", "user"}, {"content", content}}}}};
      QNetworkRequest request{QUrl(ApiEndpoint)};
      request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
      request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                           QNetworkRequest::ManualRedirectPolicy);
      request.setRawHeader("Authorization", "Bearer " + key);
      key.fill('\0');
      m_response.clear();
      m_abortReason.clear();
      m_requestLimit = m_patchLimit->value();
      m_outputName   = m_name->text();
      m_autoLoad     = m_load->isChecked();
      m_reply        = m_network->post(
                 request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
      connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        if (m_response.size() + m_reply->bytesAvailable() > MaxReplyBytes) {
          abort(tr("The API response exceeded the size limit."));
          return;
        }
        m_response += m_reply->readAll();
      });
      connect(m_reply, &QNetworkReply::finished, this, [this] { finish(); });
      m_timeout->start(600000);
      setBusy(true);
      status(
          tr("Generating the model… You can continue working or cancel this "
             "request."));
    } catch (const std::exception &e) {
      status(QString::fromUtf8(e.what()));
    }
  }

  void exportReferences() {
    if (m_references.empty()) return;
    const auto root = QFileDialog::getExistingDirectory(
        this, tr("Export ChatGPT Reference Bundle"));
    if (root.isEmpty()) return;
    QTemporaryDir folder(QDir(root).filePath("OT3D-References-XXXXXX"));
    if (!folder.isValid()) {
      status(tr("Could not create a reference folder."));
      return;
    }
    const auto write = [&](const QString &file, const QByteArray &data) {
      QFile out(QDir(folder.path()).filePath(file));
      return out.open(QIODevice::WriteOnly) && out.write(data) == data.size() &&
             out.flush();
    };
    for (const auto &r : m_references) {
      if (!write(r.name, r.png)) {
        status(tr("Could not save reference images."));
        return;
      }
    }
    if (!write("prompt.txt", prompt().toUtf8())) {
      status(tr("Could not save the prompt."));
      return;
    }
    folder.setAutoRemove(false);
    status(tr("Exported to %1. Attach the PNGs in ChatGPT, paste prompt.txt, "
              "then save the returned MDL and use Import Model.")
               .arg(folder.path()));
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder.path()));
    QDesktopServices::openUrl(QUrl("https://chatgpt.com/"));
  }

  void saveRejected() {
    auto path =
        QFileDialog::getSaveFileName(this, tr("Save Rejected API Text"),
                                     "Rejected-Model.txt", tr("Text (*.txt)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(".txt", Qt::CaseInsensitive)) path += ".txt";
    if (QFileInfo::exists(path)) {
      status(tr("Choose an unused filename for the rejected text."));
      return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        file.write(m_rejected) != m_rejected.size() || !file.flush())
      status(tr("Could not export the rejected text."));
    else
      status(tr("Saved as text for inspection. No model was loaded."));
  }

  void importModel(bool test = false) {
    const auto path =
        test ? QString(":/3dlibrary/OT3D-Test-Pipe.mdl")
             : QFileDialog::getOpenFileName(
                   this, tr("Import Generated Model"), QString(),
                   tr("Animation:Master model (*.mdl);;Text file (*.txt)"));
    if (path.isEmpty()) return;
    const bool previousContext = m_contextChanged;
    try {
      QFile file(path);
      if (!file.open(QIODevice::ReadOnly) ||
          file.size() > qint64(otam::GeneratedModelBytes))
        throw std::runtime_error(
            "Cannot read the generated model or it exceeds the size limit.");
      // Explicit manual import targets the accessible current scene, not a
      // possibly unrelated scene from an earlier browser session.
      m_contextChanged = !PrimitiveLibrary::canLoadModel();
      auto *frame      = TApp::instance()->getCurrentFrame();
      acceptModel(file.read(qint64(otam::GeneratedModelBytes) + 1),
                  QFileInfo(path).completeBaseName(), m_patchLimit->value(),
                  m_load->isChecked(),
                  frame->isEditingScene() ? frame->getFrame() : 0);
    } catch (const std::exception &e) {
      status(tr("Model rejected: %1").arg(QString::fromUtf8(e.what())));
    } catch (...) {
      status(tr("Model could not be saved."));
    }
    m_contextChanged = previousContext || m_contextChanged;
    setBusy(false);
  }

public:
  explicit ChatGPTModelPanel(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    auto *form = new QFormLayout;
    m_scope    = new QComboBox(this);
    m_scope->addItems(
        {tr("Current drawing"), tr("Level sequence (up to 8 drawings)")});
    m_capture      = new QPushButton(tr("Capture Selected Level"), this);
    auto *scopeRow = new QHBoxLayout;
    scopeRow->addWidget(m_scope);
    scopeRow->addWidget(m_capture);
    form->addRow(tr("Source:"), scopeRow);
    m_source = new QLabel(tr("No source captured."), this);
    m_source->setTextFormat(Qt::PlainText);
    m_source->setWordWrap(true);
    form->addRow(m_source);
    layout->addLayout(form);
    m_previews = new QListWidget(this);
    m_previews->setViewMode(QListView::IconMode);
    m_previews->setIconSize(QSize(96, 96));
    m_previews->setResizeMode(QListView::Adjust);
    m_previews->setSelectionMode(QAbstractItemView::NoSelection);
    m_previews->setMaximumHeight(150);
    layout->addWidget(m_previews);
    layout->addWidget(new QLabel(tr("Prompt:"), this));
    m_prompt = new QPlainTextEdit(tr(DefaultPrompt), this);
    m_prompt->setMinimumHeight(100);
    layout->addWidget(m_prompt, 1);
    auto *settings = new QFormLayout;
    m_name         = new QLineEdit("Generated_Model", this);
    settings->addRow(tr("Model filename:"), m_name);
    m_patchLimit = new QSpinBox(this);
    m_patchLimit->setRange(1, int(otam::GeneratedModelMaxPatches));
    m_patchLimit->setValue(200);
    settings->addRow(tr("Maximum patches:"), m_patchLimit);
    m_model = new QLineEdit(DefaultModel, this);
    settings->addRow(tr("OpenAI API model:"), m_model);
    auto *keyRow = new QHBoxLayout;
    QSettings persistent;
    m_keyPath = new QLineEdit(
        persistent.value("ChatGPTModelPanel/keyFile").toString(), this);
    m_keyPath->setPlaceholderText(tr("api_key.txt (or OPENAI_API_KEY)"));
    auto *browse = new QPushButton(tr("Browse…"), this);
    keyRow->addWidget(m_keyPath, 1);
    keyRow->addWidget(browse);
    settings->addRow(tr("API key file:"), keyRow);
    layout->addLayout(settings);
    m_load =
        new QCheckBox(tr("Load into a new Xsheet column after saving"), this);
    m_load->setChecked(true);
    layout->addWidget(m_load);
    auto *apiButtons = new QHBoxLayout;
    m_generate       = new QPushButton(tr("Generate via API"), this);
    m_cancel         = new QPushButton(tr("Cancel"), this);
    apiButtons->addWidget(m_generate, 1);
    apiButtons->addWidget(m_cancel);
    layout->addLayout(apiButtons);
    auto *manual = new QHBoxLayout;
    m_export     = new QPushButton(tr("Export & Open ChatGPT"), this);
    m_import     = new QPushButton(tr("Import Model…"), this);
    manual->addWidget(m_export);
    manual->addWidget(m_import);
    layout->addLayout(manual);
    m_test = new QPushButton(tr("Test with 4-Patch Pipe (Offline)"), this);
    m_test->setToolTip(
        tr("Save a purple test pipe using the current patch limit and Xsheet "
           "option. No API request."));
    layout->addWidget(m_test);
    m_saveRejected = new QPushButton(tr("Save Rejected API Text…"), this);
    layout->addWidget(m_saveRejected);
    connect(m_test, &QPushButton::clicked, this, [this] { importModel(true); });
    connect(m_saveRejected, &QPushButton::clicked, this,
            [this] { saveRejected(); });
    m_loadSaved = new QPushButton(tr("Load Saved Model into Xsheet"), this);
    layout->addWidget(m_loadSaved);
    m_status =
        new QLabel(tr("API billing is separate from ChatGPT. Export/import "
                      "uses your browser account manually."),
                   this);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_status);
    m_network = new QNetworkAccessManager(this);
    m_timeout = new QTimer(this);
    m_timeout->setSingleShot(true);
    connect(m_timeout, &QTimer::timeout, this,
            [this] { abort(tr("Generation timed out. No model was saved.")); });
    connect(m_capture, &QPushButton::clicked, this, [this] { capture(); });
    connect(m_scope, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this] {
              m_previews->clear();
              m_references.clear();
              m_source->setText(tr("Capture selected level again."));
              setBusy(false);
            });
    connect(browse, &QPushButton::clicked, this, [this] {
      if (m_reply) return;
      const auto path = QFileDialog::getOpenFileName(
          this, tr("Select api_key.txt"), m_keyPath->text(),
          tr("Text files (*.txt)"));
      if (!path.isEmpty()) m_keyPath->setText(path);
    });
    connect(m_generate, &QPushButton::clicked, this, [this] { generate(); });
    connect(m_cancel, &QPushButton::clicked, this,
            [this] { abort(tr("Generation canceled. No model was saved.")); });
    connect(m_export, &QPushButton::clicked, this,
            [this] { exportReferences(); });
    connect(m_import, &QPushButton::clicked, this, [this] { importModel(); });
    connect(m_loadSaved, &QPushButton::clicked, this, [this] {
      auto *frame = TApp::instance()->getCurrentFrame();
      try {
        status(PrimitiveLibrary::loadModel(
                   m_savedPath, frame->isEditingScene() ? frame->getFrame() : 0)
                   ? tr("Loaded the saved model into a new Xsheet column.")
                   : tr("Could not load the model. Stop playback and select "
                        "the top-level Xsheet."));
      } catch (...) {
        status(tr("Could not load the saved model."));
      }
    });
    auto *app = TApp::instance();
    connect(app->getCurrentScene(), &TSceneHandle::sceneSwitched, this,
            [this] { m_contextChanged = true; });
    connect(app->getCurrentXsheet(), &TXsheetHandle::xsheetSwitched, this,
            [this] { m_contextChanged = true; });
    setBusy(false);
  }
  ~ChatGPTModelPanel() override {
    if (m_reply) {
      m_reply->disconnect(this);
      m_reply->abort();
    }
  }
};

class ChatGPTModelFactory final : public TPanelFactory {
public:
  ChatGPTModelFactory() : TPanelFactory("ChatGPTModelGenerator") {}
  void initialize(TPanel *panel) override {
    panel->setWidget(new ChatGPTModelPanel(panel));
    panel->setWindowTitle(tr("ChatGPT Model Generator"));
    panel->allowMultipleInstances(false);
  }
} factory;
OpenFloatingPanel openGenerator(MI_OpenChatGPTModelGenerator,
                                "ChatGPTModelGenerator",
                                tr("ChatGPT Model Generator"));
}  // namespace
