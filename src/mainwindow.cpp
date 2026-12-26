#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <algorithm>
#include <iterator>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    createTimers();
    createChart();
    setupTable();
    setupGUI();

    settingsLoadAll();
    on_spinBoxProcessingDelay_valueChanged(ui->spinBoxProcessingDelay->value()); // apply even if unchanged from the .ui default
    setupToolsMenu();
    setupThemeControls();
    setupToolBar();
    applyTheme();
    applyOpenGl(); // saved preferences
    applyChartEngine();

    infoDialog.setFixedSize(800, 600);

    // Help -> What's new: the changelog tab of the info window (the action was defined but never shown).
    ui->actionWhat_s_new->setText("What's new");
    ui->actionWhat_s_new->setEnabled(true);
    ui->menuHelp->insertAction(ui->actionInfo, ui->actionWhat_s_new);

    connect(qApp, SIGNAL(aboutToQuit()), this, SLOT(on_aboutToQuitSlot()));
}

MainWindow::~MainWindow()
{
    delete ui;
}

void MainWindow::handleSerialConnectionLost(const QString &reason)
{
    if (waitingForReconnect || !serial.isOpen())
        return; // errors keep coming while the device is gone

    addLog("App >>\t Serial port error: " + reason, true);

    if (!ui->checkBoxAutoReconnect->isChecked())
    {
        ui->pushButtonSerialConnect->setChecked(false); // closes the port via toggled slot
        return;
    }

    serialPipeline.flush();
    serial.end();

    // Everything else that is plugged in now is another device, even if it looks the same.
    otherPortsAtLoss.clear();
    for (const auto &port : PortIdentity::available())
        if (port.portName != connectedPort.portName)
            otherPortsAtLoss.append(port.portName);

    waitingForReconnect = true;
    reconnectTimer.start();
    ui->pushButtonSerialConnect->setText("Reconnecting... (click to cancel)");
    addLog("App >>\t Waiting for " + connectedPort.portName + " to come back...", true);
}

void MainWindow::tryReconnect()
{
    otherPortsAtLoss = PortIdentity::stillPresent(otherPortsAtLoss, knownPorts);
    const QString portName = PortIdentity::findMatch(connectedPort, knownPorts, otherPortsAtLoss);
    if (portName.isEmpty())
        return;

    // The device can take a moment before it accepts connections - just retry on the next tick.
    if (!openSerialPort(portName))
        return;

    stopReconnecting();
    refreshDeviceList();
    const int index = ui->comboBoxDevices->findData(portName);
    if (index >= 0)
        ui->comboBoxDevices->setCurrentIndex(index);
    addLog("App >>\t Reconnected to " + portName + ".", true);
}

void MainWindow::stopReconnecting()
{
    waitingForReconnect = false;
    reconnectTimer.stop();
}

void MainWindow::startDemo(int rateHz)
{
    demoRate = rateHz;
    demoListed = true;
    refreshDeviceList();

    const int index = ui->comboBoxDevices->findData(demoPortId);
    if (index < 0)
        return;

    ui->comboBoxDevices->setCurrentIndex(index);
    ui->tabWidgetControlSection->setCurrentIndex(TAB_INDEX::SERIAL_USB);
    ui->pushButtonEnablePlot->setChecked(false); // checked == plotting disabled
    ui->checkBoxAutoTrack->setChecked(true);

    if (ui->pushButtonSerialConnect->isChecked())
        ui->pushButtonSerialConnect->setChecked(false);
    ui->pushButtonSerialConnect->setChecked(true);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (serial.isOpen() || networkUDP.isOpen() || demo.isOpen())
    {
        QMessageBox::StandardButton resBtn = QMessageBox::question(this, "About to exit...", tr("Connection open. Are you sure ? \n"),
                                                                   QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (resBtn == QMessageBox::No)
            event->ignore();
        else
            event->accept();
    }
}

void MainWindow::on_aboutToQuitSlot()
{
    settingsSaveAll();
}

void MainWindow::createTimers()
{
    this->serialDeviceCheckTimer = new QTimer(this);
    this->radioButtonTimer = new QTimer(this);

    connect(serialDeviceCheckTimer, SIGNAL(timeout()), this, SLOT(on_updateSerialDeviceList()));
    connect(&fileReader, &FileReader::loaded, this, &MainWindow::handleFileLoaded);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &MainWindow::applyTheme);

    updatePartialLineTimeout();
    connectTransport(&serial, &serialPipeline);
    connectTransport(&demo, &serialPipeline); // demo stands in for a serial device
    connectTransport(&networkUDP, &udpPipeline);

    connect(&serial, &Transport::connectionLost, this, &MainWindow::handleSerialConnectionLost, Qt::QueuedConnection);

    chartRefreshTimer.setSingleShot(true);
    connect(&chartRefreshTimer, &QTimer::timeout, this, &MainWindow::refreshChart);
    setChartRefreshRate(preferences.chartRefreshRate);

    reconnectTimer.setInterval(500);
    connect(&reconnectTimer, &QTimer::timeout, &portScanner, &PortScanner::scan); // result -> handlePortScan -> tryReconnect
    connect(&portScanner, &PortScanner::scanned, this, &MainWindow::handlePortScan);
    connect(radioButtonTimer, &QTimer::timeout, this, [this]()
            { ui->radioButtonDeviceUpdate->setChecked(false); });
}

void MainWindow::setupOrientationView()
{
    auto *page = new QWidget(this);
    page->setObjectName("pageOrientation");
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);

    orientationView = new OrientationView(page);
    layout->addWidget(orientationView, 1);

    auto makeLabelEdit = [page](const char *name, const QString &text, const QString &tip)
    {
        auto *edit = new QLineEdit(text, page);
        edit->setObjectName(name);
        edit->setToolTip(tip);
        edit->setMaximumWidth(110);
        return edit;
    };
    auto *roll = makeLabelEdit("lineEditOrientationRoll", "roll", "Label whose value is the roll angle (right side down = positive)");
    auto *pitch = makeLabelEdit("lineEditOrientationPitch", "pitch", "Label whose value is the pitch angle (nose up = positive)");
    auto *yaw = makeLabelEdit("lineEditOrientationYaw", "yaw", "Label whose value is the yaw / heading (clockwise from above = positive)");
    auto *radians = new QCheckBox("Values in radians", page);
    radians->setObjectName("checkBoxOrientationRadians");
    auto *back = new QPushButton("Back to chart", page);
    back->setObjectName("pushButtonOrientationBack");
    connect(back, &QPushButton::clicked, this, &MainWindow::on_actionPlotter_triggered);

    auto *controls = new QHBoxLayout;
    controls->addWidget(new QLabel("Roll:", page));
    controls->addWidget(roll);
    controls->addWidget(new QLabel("Pitch:", page));
    controls->addWidget(pitch);
    controls->addWidget(new QLabel("Yaw:", page));
    controls->addWidget(yaw);
    controls->addWidget(radians);
    controls->addStretch(1);
    controls->addWidget(back);
    layout->addLayout(controls);

    ui->stackedWidgetGraphView->addWidget(page);
    ui->action3D_orientation->setEnabled(true);

    // The demo device adds roll/pitch/yaw while the 3D view is shown.
    connect(ui->stackedWidgetGraphView, &QStackedWidget::currentChanged, this, [this, page](int)
            {
                const bool orientationShown = ui->stackedWidgetGraphView->currentWidget() == page;
                demo.setOrientationOutput(orientationShown);
                if (orientationShown)
                {
                    orientationDirty = true;
                    requestChartRefresh();
                }
            });
}

// Keeps the latest roll / pitch / yaw from parsed data; the view is updated on the refresh tick.
void MainWindow::updateOrientation(const QStringList &labels, const QList<double> &values)
{
    const QString names[3] = {findChild<QLineEdit *>("lineEditOrientationRoll")->text().trimmed(),
                              findChild<QLineEdit *>("lineEditOrientationPitch")->text().trimmed(),
                              findChild<QLineEdit *>("lineEditOrientationYaw")->text().trimmed()};
    bool changed = false;
    const auto count = qMin(labels.count(), values.count());
    for (auto i = 0; i < count; ++i)
    {
        for (int axis = 0; axis < 3; ++axis)
        {
            if (!names[axis].isEmpty() && labels[i].compare(names[axis], Qt::CaseInsensitive) == 0)
            {
                orientationValues[axis] = values[i];
                orientationReceived = true;
                changed = true;
            }
        }
    }

    if (changed)
    {
        orientationDirty = true;
        requestChartRefresh();
    }
}

void MainWindow::refreshOrientationView()
{
    orientationDirty = false;
    if (!orientationReceived)
    {
        orientationView->setHasData(false);
        return;
    }

    const bool radians = findChild<QCheckBox *>("checkBoxOrientationRadians")->isChecked();
    auto degrees = [radians](double value) { return radians ? qRadiansToDegrees(value) : value; };
    orientationView->setOrientation(degrees(orientationValues[0]), degrees(orientationValues[1]), degrees(orientationValues[2]));
}

// An "Options" button with a popup panel below (or above, near the screen bottom).
QFrame *MainWindow::makeOptionsPopup(QToolButton *button, const QString &objectName)
{
    button->setText("Options");
    button->setArrowType(Qt::DownArrow);
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    auto *panel = new QFrame(this, Qt::Popup);
    panel->setObjectName(objectName);
    panel->setProperty("optionsPopup", true); // styled by the theme
    panel->setFrameShape(QFrame::StyledPanel);

    connect(button, &QToolButton::clicked, this, [button, panel]()
            {
                panel->adjustSize();
                QPoint position = button->mapToGlobal(QPoint(button->width() - panel->width(), button->height()));
                if (const QScreen *screen = button->screen())
                {
                    const QRect available = screen->availableGeometry();
                    if (position.y() + panel->height() > available.bottom())
                        position.setY(button->mapToGlobal(QPoint(0, 0)).y() - panel->height());
                    position.setX(qBound(available.left(), position.x(), available.right() - panel->width()));
                }
                panel->move(position);
                panel->show();
            });
    return panel;
}

// Same idea for the chart: the three rows of options under the chart become part of the Pause row
// plus an "Options" popup, so the chart gets the height.
void MainWindow::setupChartOptions()
{
    // ----- Row under the chart (next to Pause and the history scroll bar) ----- //
    ui->checkBoxAutoTrack->setText("Auto-scroll");
    ui->checkBoxAutoTrack->setToolTip("Follow the newest data (X on the chart)");
    ui->spinBoxScrollingTimeRange->setPrefix("Last ");
    ui->spinBoxScrollingTimeRange->setSuffix(" s");
    ui->spinBoxScrollingTimeRange->setToolTip("Visible time window while auto-scrolling");
    ui->pushButtonClearGraphs->setToolTip("Remove the plotted data, keep the graphs");

    auto *optionsButton = new QToolButton(this);
    optionsButton->setObjectName("toolButtonChartOptions");
    optionsButton->setToolTip("Chart options");

    chartBarLayout->addWidget(ui->checkBoxAutoTrack);
    chartBarLayout->addWidget(ui->spinBoxScrollingTimeRange);
    chartBarLayout->addWidget(ui->pushButtonClearGraphs);
    ui->toolButtonAdvancedGraphMenu->setMinimumWidth(0); // sized for the old grid
    ui->toolButtonAdvancedGraphMenu->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    chartBarLayout->addWidget(ui->toolButtonAdvancedGraphMenu);
    chartBarLayout->addWidget(optionsButton);

    // ----- Options popup ----- //
    QFrame *panel = makeOptionsPopup(optionsButton, "chartOptionsPanel");
    auto *panelLayout = new QVBoxLayout(panel);

    ui->checkBoxEnableTracer->setText("Tracer");
    ui->checkBoxAutoRescaleY->setText("Auto-scale Y");
    ui->checkBoxAutoRescaleY->setToolTip("Fit the value axis to the data while auto-scrolling");
    ui->pushButtonEnablePlot->setToolTip("Stop adding new data to the chart (the text view and logging continue)");
    on_pushButtonEnablePlot_toggled(ui->pushButtonEnablePlot->isChecked()); // new button texts

    auto *tracerRow = new QHBoxLayout;
    tracerRow->addWidget(ui->checkBoxEnableTracer);
    tracerRow->addWidget(ui->comboBoxTracerStyle, 1);

    checkBoxShowPointMarkers = new QCheckBox("Mark data points", panel);
    checkBoxShowPointMarkers->setObjectName("checkBoxShowPointMarkers");
    checkBoxShowPointMarkers->setToolTip("Draw a small dot on every data point (useful for sparse data)");
    connect(checkBoxShowPointMarkers, &QCheckBox::toggled, this, [this]()
            {
                for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
                    styleGraph(ui->widgetChart->graph(i));
                ui->widgetChart->replot();
            });

    auto *viewGroup = new QGroupBox("View", panel);
    auto *viewForm = new QFormLayout(viewGroup);
    viewForm->addRow(ui->checkBoxShowLegend);
    viewForm->addRow(checkBoxShowPointMarkers);
    viewForm->addRow(tracerRow);
    viewForm->addRow(ui->checkBoxAutoRescaleY);
    viewForm->addRow("Plotting:", ui->pushButtonEnablePlot);

    ui->spinBoxMaxGraphs->setPrefix(QString());
    ui->spinBoxMaxGraphs->setKeyboardTracking(false); // typing "15" must not limit to 1 graph on the way
    ui->spinBoxMaxGraphs->setSuffix(QString());
    ui->spinBoxMaxTimeRange->setPrefix(QString());
    ui->spinBoxMaxTimeRange->setSuffix(" s");
    ui->spinBoxMaxTimeRange->setSpecialValueText("forever"); // 0 = keep everything
    ui->spinBoxRemoveOldLabels->setPrefix(QString());
    ui->spinBoxRemoveOldLabels->setSuffix(" updates");
    ui->spinBoxRemoveOldLabels->setSpecialValueText("never"); // 0 = keep graphs
    ui->spinBoxRemoveOldLabels->setToolTip("Remove a graph after this many updates without new data for it");
    ui->lineEditCustomParsingRules->setMinimumWidth(180);
    ui->lineEditCustomParsingRules->setPlaceholderText("label1 || label2, label 3 ...");
    ui->lineEditCustomParsingRules->setToolTip("Graph labels to include or exclude, separated by || or commas (spaces are part of a label)");

    auto *graphsGroup = new QGroupBox("Graphs", panel);
    auto *graphsForm = new QFormLayout(graphsGroup);
    graphsForm->addRow("Show graphs:", ui->comboBoxGraphDisplayMode);
    graphsForm->addRow("Labels:", ui->lineEditCustomParsingRules);
    graphsForm->addRow("Max graphs:", ui->spinBoxMaxGraphs);
    graphsForm->addRow("Keep data for:", ui->spinBoxMaxTimeRange);
    graphsForm->addRow("Remove silent graph after:", ui->spinBoxRemoveOldLabels);

    auto *clockRow = new QHBoxLayout;
    clockRow->addWidget(ui->lineEditExternalClockLabel, 1);
    clockRow->addWidget(ui->comboBoxExternalTimeFormat);

    auto *timeGroup = new QGroupBox("Time", panel);
    auto *timeForm = new QFormLayout(timeGroup);
    timeForm->addRow("Time reference:", ui->comboBoxClockSource);
    timeForm->addRow("External clock:", clockRow);

    panelLayout->addWidget(viewGroup);
    panelLayout->addWidget(graphsGroup);
    panelLayout->addWidget(timeGroup);
    panelLayout->addWidget(ui->pushButtonClearAll);

    // The old panel is now empty.
    ui->scrollArea->hide();
}

// Replaces the crowded, horizontally scrolling options area under the text view with one row of
// frequently used actions and an "Options" popup for the rest. The existing widgets are re-parented,
// so their slots and saved settings are unchanged.
void MainWindow::setupTextViewOptions()
{
    // ----- Row under the text view ----- //
    auto *bar = new QWidget(this);
    bar->setObjectName("textViewBar");
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 4, 0, 0);

    ui->pushButtonTextLogToggle->setText("Pause text");
    ui->pushButtonTextLogToggle->setToolTip("Stop adding received text to the view (plotting and logging continue)");
    ui->checkBoxScrollToButtom->setText("Auto-scroll");
    ui->pushButtonSerialLogScrollown->setText("Newest");
    ui->pushButtonSerialLogScrollown->setToolTip("Scroll to the newest line");
    ui->pushButtonClear->setToolTip("Clear the text view");
    ui->lineEditHighlight->setPlaceholderText("Highlight text (Enter)");
    ui->lineEditHighlight->setClearButtonEnabled(true);
    ui->lineEditHighlight->setMinimumWidth(80);

    auto *optionsButton = new QToolButton(bar);
    optionsButton->setObjectName("toolButtonTextViewOptions");
    optionsButton->setToolTip("Text view options");

    row->addWidget(ui->pushButtonTextLogToggle);
    row->addWidget(ui->checkBoxScrollToButtom);
    row->addWidget(ui->pushButtonSerialLogScrollown);
    row->addWidget(ui->pushButtonClear);
    row->addWidget(ui->lineEditHighlight, 1);
    row->addWidget(optionsButton);

    // ----- Options popup ----- //
    QFrame *panel = makeOptionsPopup(optionsButton, "textViewOptionsPanel");
    auto *panelLayout = new QVBoxLayout(panel);

    ui->checkBoxShowTime->setText("Timestamps");
    ui->checkBoxWrapText->setText("Wrap long lines");
    ui->checkBoxShowControlChars->setText("Show control characters (\\r \\n \\t, spaces as dots)");
    ui->checkBoxSendKey->setText("Send key presses typed in the text view");
    ui->spinBoxMaxLines->setPrefix(QString());
    ui->spinBoxMaxLines->setSuffix(" lines");
    ui->spinBoxProcessingDelay->setPrefix(QString());
    ui->spinBoxProcessingDelay->setSuffix(" ms");
    ui->spinBoxProcessingDelay->setToolTip("Received data is collected for this long before the view is updated");

    auto *displayGroup = new QGroupBox("Display", panel);
    auto *displayForm = new QFormLayout(displayGroup);
    displayForm->addRow("Format:", ui->comboBoxFormat);
    displayForm->addRow("New data:", ui->comboBoxAddTextMode);
    displayForm->addRow("Whitespace:", ui->comboBoxTextProcessing);
    displayForm->addRow("Show:", ui->comboBoxMessagesDisplayMode);
    displayForm->addRow("Keep at most:", ui->spinBoxMaxLines);
    displayForm->addRow(ui->checkBoxShowTime);
    displayForm->addRow(ui->checkBoxWrapText);
    displayForm->addRow(ui->checkBoxShowControlChars);

    auto *inputGroup = new QGroupBox("Input", panel);
    auto *inputForm = new QFormLayout(inputGroup);
    inputForm->addRow(ui->checkBoxSendKey);
    inputForm->addRow("Processing delay:", ui->spinBoxProcessingDelay);

    panelLayout->addWidget(displayGroup);
    panelLayout->addWidget(inputGroup);

    // The old area is now empty.
    const int index = ui->verticalLayout_2->indexOf(ui->scrollAreaTextLogOptions);
    ui->scrollAreaTextLogOptions->hide();
    ui->verticalLayout_2->insertWidget(index, bar);
}

// The old "File storage" tab mixed loading files and writing logs in a cramped, scrolling layout.
// It becomes two tabs: "Logging" (with a full-width log folder) and "Load file".
void MainWindow::setupLoggingTabs()
{
    QWidget *loggingPage = ui->tabLogs;
    QTabWidget *tabs = ui->tabWidgetControlSection;

    // ----- Logging ----- //
    ui->pushButtonLogging->setToolTip("Write received data to a file in the log folder");
    ui->checkBoxAutoLogging->setText("Auto-log");
    ui->checkBoxAutoLogging->setToolTip("Start a new, date-stamped log file in the log folder every time you connect");
    ui->checkBoxSimplifyLog->setText("Simplify whitespace");
    ui->checkBoxTruncateFileOnSave->setText("Overwrite existing file");
    ui->lineEditSaveLogPath->setPlaceholderText("Folder for log files");
    ui->lineEditSaveLogPath->setToolTip("Log files - including automatic ones - are written to this folder");
    ui->lineEditSaveLogPath->setMinimumWidth(220);
    ui->pushButtonLogPath->setText("Browse...");
    ui->pushButtonLogPath->setMaximumWidth(QWIDGETSIZE_MAX); // the .ui sized it for "..."
    ui->pushButtonSetDefaultLogPath->setText("Default");
    ui->pushButtonSetDefaultLogPath->setToolTip(defaultLogPath());
    ui->pushButtonAddDateTime->setText("Add date/time");
    ui->lineEditSaveFileName->setPlaceholderText("Log file name");
    ui->checkBoxAppendDate->hide(); // was never used by the code

    auto *openFolder = new QPushButton("Open folder", loggingPage);
    openFolder->setObjectName("pushButtonOpenLogFolder");
    connect(openFolder, &QPushButton::clicked, this, [this]()
            {
                QDir().mkpath(ui->lineEditSaveLogPath->text());
                QDesktopServices::openUrl(QUrl::fromLocalFile(ui->lineEditSaveLogPath->text()));
            });

    auto *logging = new QGridLayout;
    logging->addWidget(ui->pushButtonLogging, 0, 0);
    logging->addWidget(ui->checkBoxAutoLogging, 0, 1);
    auto *formatRow = new QHBoxLayout;
    formatRow->addWidget(new QLabel("Format:", loggingPage));
    formatRow->addWidget(ui->comboBoxLogFormat);
    formatRow->addWidget(new QLabel("Text:", loggingPage));
    formatRow->addWidget(ui->comboBoxLoggingMode);
    formatRow->addWidget(ui->checkBoxSimplifyLog);
    formatRow->addWidget(ui->checkBoxTruncateFileOnSave);
    formatRow->addStretch(1);
    logging->addLayout(formatRow, 0, 2, 1, 4);

    logging->addWidget(new QLabel("Log folder:", loggingPage), 1, 0, Qt::AlignRight);
    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(ui->lineEditSaveLogPath, 1);
    folderRow->addWidget(ui->pushButtonLogPath);
    folderRow->addWidget(ui->pushButtonSetDefaultLogPath);
    folderRow->addWidget(openFolder);
    folderRow->addSpacing(12);
    folderRow->addWidget(new QLabel("File name:", loggingPage));
    folderRow->addWidget(ui->lineEditSaveFileName);
    folderRow->addWidget(ui->pushButtonAddDateTime);
    logging->addLayout(folderRow, 1, 1, 1, 5);
    logging->setColumnStretch(5, 1);

    // Replace the old layout (its labels and scroll area are no longer needed).
    for (QWidget *old : {static_cast<QWidget *>(ui->scrollArea_2), static_cast<QWidget *>(ui->line), static_cast<QWidget *>(ui->label_11),
                         static_cast<QWidget *>(ui->label_13), static_cast<QWidget *>(ui->label_21),
                         static_cast<QWidget *>(ui->label_22)})
        old->hide();
    delete loggingPage->layout();
    loggingPage->setLayout(logging);

    const int loggingIndex = tabs->indexOf(loggingPage);
    tabs->setTabText(loggingIndex, "Logging"); // loading files: File -> Import...
}

// The connection area at the bottom: no title (the tabs say what it is), tighter margins and
// normal-height buttons, so more height goes to the text view and the chart.
void MainWindow::setupControlSection()
{
    ui->groupBoxSettings->setTitle(QString());
    for (auto i = 0; i < ui->tabWidgetControlSection->count(); ++i)
    {
        QWidget *page = ui->tabWidgetControlSection->widget(i);
        if (page->layout())
            page->layout()->setContentsMargins(6, 4, 6, 4);
        for (QGridLayout *grid : page->findChildren<QGridLayout *>())
            grid->setVerticalSpacing(4);
        for (QPushButton *button : page->findChildren<QPushButton *>())
            button->setMinimumHeight(0); // the .ui forced 30 px
    }

    // A tab widget is as tall as its tallest page; size it to the current page instead.
    auto fitCurrentTab = [this]()
    {
        QTabWidget *tabs = ui->tabWidgetControlSection;
        for (auto i = 0; i < tabs->count(); ++i)
            tabs->widget(i)->setSizePolicy(QSizePolicy::Preferred, i == tabs->currentIndex() ? QSizePolicy::Preferred : QSizePolicy::Ignored);
        tabs->updateGeometry();
    };
    connect(ui->tabWidgetControlSection, &QTabWidget::currentChanged, this, fitCurrentTab);
    fitCurrentTab();
}

void MainWindow::setupGUI()
{
    setupLoggingTabs();
    setupControlSection();
    setupOrientationView();
    setupTextViewOptions();
    setupChartOptions();

    // ----------------------- MainWindow ----------------------- //
    {
        connect(ui->comboBoxSend->lineEdit(), SIGNAL(returnPressed()), this, SLOT(on_comboBoxSendReturnPressedSlot()));
        ui->comboBoxSend->setInsertPolicy(QComboBox::NoInsert); // history is managed by CommandHistory
        // Key presses arrive at the combo box (its line edit forwards focus to it), so filter both;
        // otherwise QComboBox's own Up/Down would step through the list in the wrong direction.
        ui->comboBoxSend->installEventFilter(this);
        ui->comboBoxSend->lineEdit()->installEventFilter(this);
        ui->comboBoxSend->lineEdit()->setPlaceholderText("Type a command, Enter to send, Up/Down for history");

        // Periodic send
        checkBoxRepeatSend = new QCheckBox("Repeat every", this);
        checkBoxRepeatSend->setObjectName("checkBoxRepeatSend");
        checkBoxRepeatSend->setToolTip("Send the text periodically until unchecked or the connection closes.");
        spinBoxRepeatInterval = new QSpinBox(this);
        spinBoxRepeatInterval->setObjectName("spinBoxRepeatInterval");
        spinBoxRepeatInterval->setRange(10, 3600000);
        spinBoxRepeatInterval->setValue(1000);
        spinBoxRepeatInterval->setSuffix(" ms");
        ui->gridLayout_3->addWidget(checkBoxRepeatSend, 1, 6);
        ui->gridLayout_3->addWidget(spinBoxRepeatInterval, 1, 7);
        connect(checkBoxRepeatSend, &QCheckBox::toggled, this, &MainWindow::setRepeatSend);
        connect(spinBoxRepeatInterval, QOverload<int>::of(&QSpinBox::valueChanged), &repeatSendTimer, QOverload<int>::of(&QTimer::setInterval));
        connect(&repeatSendTimer, &QTimer::timeout, this, [this]()
                {
                    if (!sendText(repeatSendText))
                        checkBoxRepeatSend->setChecked(false);
                });

        // Macros
        macroBar = new MacroBar(this);
        macroBar->setObjectName("macroBar");
        ui->gridLayout_3->addWidget(macroBar, 1, 8); // same row as the send box, no extra line
        connect(macroBar, &MacroBar::sendRequested, this, [this](const QString &text)
                { sendText(text); });
        this->setWindowTitle(this->windowTitle() + " " + VERSION);
    }
    // ---------------------------------------------------------- //

    // ----------------------- textBrowserLogs ----------------------- //
    {
        ui->textBrowserLogs->document()->setMaximumBlockCount(ui->spinBoxMaxLines->value());

        if (ui->checkBoxWrapText->isChecked() == true)
            ui->textBrowserLogs->setLineWrapMode(QPlainTextEdit::LineWrapMode::WidgetWidth);
        else
            ui->textBrowserLogs->setLineWrapMode(QPlainTextEdit::LineWrapMode::NoWrap);

    }
    // ---------------------------------------------------------------- //

    // ----------------------- standardBaudRates ----------------------- //
    {
        foreach (auto item, serial.getAvailibleBaudRates())
            ui->comboBoxBaudRates->addItem(QString::number(item));

        ui->comboBoxBaudRates->setCurrentIndex(ui->comboBoxBaudRates->count() / 2); // select middle

        // Any rate can be typed in, e.g. 1152000 or 2000000 (issue #5).
        ui->comboBoxBaudRates->setValidator(new QIntValidator(1, 100000000, ui->comboBoxBaudRates));
        ui->comboBoxBaudRates->setToolTip("Pick a standard baud rate or type any other, e.g. 2000000");
    }
    // ----------------------------------------------------------------- //

    if (ui->checkBoxAutoRefresh->isChecked())
    {
        serialDeviceCheckTimer->start(SERIAL_DEVICE_CHECK_TIMER_INTERVAL);
        ui->pushButtonRefresh->setEnabled(false);
    }
    else
    {
        ui->pushButtonRefresh->setEnabled(true);
    }

    // ----------------------- comboBoxGraphDisplayMode ----------------------- //
    {
        if (ui->comboBoxGraphDisplayMode->currentIndex() == 0)
            ui->lineEditCustomParsingRules->setEnabled(false);
        else
            ui->lineEditCustomParsingRules->setEnabled(true);
    }
    // ----------------------------------------------------------------- //

    ui->comboBoxExternalTimeFormat->addItem("[ms]");
    ui->comboBoxExternalTimeFormat->setCurrentIndex(0);
    ui->lineEditSaveFileName->setText("Log.txt");
    ui->lineEditSaveLogPath->setText(defaultLogPath());
    ui->splitterGraphTable->setSizes({this->height(), 0});

    emit on_checkBoxAutoLogging_toggled(ui->checkBoxAutoLogging->isChecked());
    emit on_checkBoxShowLegend_toggled(ui->checkBoxShowLegend->isChecked());
    emit on_comboBoxClockSource_currentIndexChanged(ui->comboBoxClockSource->currentIndex());

    on_updateSerialDeviceList();
}

void MainWindow::createChart()
{
    ui->splitterReceivedData->setSizes(QList<int>({200, 400})); // default
    ui->widgetChart->setInteractions(QCP::iRangeZoom |
                                     QCP::iRangeDrag |
                                     QCP::iSelectPlottables |
                                     QCP::iSelectLegend);

    QSharedPointer<QCPAxisTickerTime> xTicker(new QCPAxisTickerTime);
    QSharedPointer<QCPAxisTicker> yTicker(new QCPAxisTicker);
    xTicker->setTimeFormat("%h:%m:%s:%z");
    xTicker->setTickCount(5);
    yTicker->setTickCount(10);
    yTicker->setTickStepStrategy(QCPAxisTicker::TickStepStrategy::tssReadability);
    ui->widgetChart->xAxis->setTicker(xTicker);
    ui->widgetChart->yAxis->setTicker(yTicker);
    ui->widgetChart->axisRect()->setupFullAxesBox(true);
    ui->widgetChart->axisRect()->insetLayout()->setInsetAlignment(0, Qt::AlignBottom | Qt::AlignLeft);
    ui->widgetChart->legend->setVisible(true);
    QFont legendFont = font();
    legendFont.setPointSizeF(legendFont.pointSizeF() * 0.9);
    ui->widgetChart->legend->setFont(legendFont);
    ui->widgetChart->legend->setIconSize(15, 10);
    ui->widgetChart->legend->setSelectableParts(QCPLegend::SelectablePart::spItems); // legend box shall not be selectable, only legend items
    ui->widgetChart->setContextMenuPolicy(Qt::ContextMenuPolicy::CustomContextMenu);
    ui->widgetChart->xAxis->setRange(-1.0, ui->spinBoxScrollingTimeRange->value());
    ui->widgetChart->yAxis->setRange(-1.0, 1.0);

    connect(ui->widgetChart, SIGNAL(mouseDoubleClick(QMouseEvent *)), this, SLOT(on_chartMouseDoubleClickHandler(QMouseEvent *)));
    connect(ui->widgetChart, SIGNAL(mousePress(QMouseEvent *)), this, SLOT(on_chartMousePressHandler(QMouseEvent *)));
    ui->widgetChart->installEventFilter(this); // chart shortcuts, see eventFilter()
    ui->textBrowserLogs->installEventFilter(this); // Alt and send-keys mode, see eventFilter()
    connect(ui->widgetChart, SIGNAL(mouseMove(QMouseEvent *)), this, SLOT(on_chartMouseMoveHandler(QMouseEvent *)));

    connect(ui->widgetChart, SIGNAL(selectionChangedByUser()), this, SLOT(on_chartSelectionChanged()));
    connect(ui->widgetChart, SIGNAL(customContextMenuRequested(QPoint)), this, SLOT(on_chartContextMenuRequest(QPoint)));
    connect(ui->widgetChart, SIGNAL(beforeReplot()), this, SLOT(on_chartBeforeReplotSlot()));


    if (ui->checkBoxEnableTracer->isChecked())
    {
        createChartTracer();
        connect(ui->widgetChart, SIGNAL(mouseMove(QMouseEvent *)), this, SLOT(on_tracerShowPointValue(QMouseEvent *)));
    }

    // ----- Pause button + history scroll bar under the chart ----- //
    pushButtonPauseChart = new QPushButton("Pause", this);
    pushButtonPauseChart->setObjectName("pushButtonPauseChart");
    pushButtonPauseChart->setCheckable(true);
    pushButtonPauseChart->setToolTip("Freeze the chart while data keeps being recorded (Space or P on the chart).");

    scrollBarChartHistory = new QScrollBar(Qt::Horizontal, this);
    scrollBarChartHistory->setObjectName("scrollBarChartHistory");
    scrollBarChartHistory->setToolTip("Scroll through the recorded history. Moving it pauses the chart.");

    chartBarLayout = new QHBoxLayout;
    auto *historyRow = chartBarLayout;
    historyRow->addWidget(pushButtonPauseChart);
    historyRow->addWidget(scrollBarChartHistory, 1);
    // Insert directly under the chart; the chart options panel moves one row down.
    int row = 0, column = 0, rowSpan = 1, columnSpan = 1;
    const int panelIndex = ui->gridLayout_12->indexOf(ui->scrollArea);
    ui->gridLayout_12->getItemPosition(panelIndex, &row, &column, &rowSpan, &columnSpan);
    ui->gridLayout_12->removeWidget(ui->scrollArea);
    ui->gridLayout_12->addLayout(historyRow, row, column, 1, columnSpan);
    ui->gridLayout_12->addWidget(ui->scrollArea, row + 1, column, rowSpan, columnSpan);

    connect(pushButtonPauseChart, &QPushButton::toggled, this, &MainWindow::setChartPaused);
    connect(scrollBarChartHistory, &QScrollBar::valueChanged, this, &MainWindow::scrollChartHistory);
    connect(ui->widgetChart->xAxis, QOverload<const QCPRange &>::of(&QCPAxis::rangeChanged), this, [this](const QCPRange &)
            { updateHistoryScrollBar(); });

    ui->textBrowserLogs->setHighlightEnabled(false);
    emit on_comboBoxLogFormat_currentIndexChanged(ui->comboBoxLogFormat->currentIndex());
}

void MainWindow::setupThemeControls()
{
    // View -> Theme menu, shared with the theme button in the menu bar corner.
    QMenu *themeMenu = ui->menuView->addMenu("Theme");
    themeActions = new QActionGroup(this);
    for (auto mode : {ThemeManager::Mode::System, ThemeManager::Mode::Light, ThemeManager::Mode::Dark})
    {
        QAction *action = themeMenu->addAction(ThemeManager::displayName(mode));
        action->setCheckable(true);
        action->setData(int(mode));
        action->setChecked(mode == ThemeManager::instance().mode());
        themeActions->addAction(action);
    }
    connect(themeActions, &QActionGroup::triggered, this, [](QAction *action)
            {
                ThemeManager::instance().apply(ThemeManager::Mode(action->data().toInt()));
                ThemeManager::instance().save();
            });

    themeButton = new QToolButton(this);
    themeButton->setObjectName("toolButtonTheme");
    themeButton->setAutoRaise(true);
    themeButton->setPopupMode(QToolButton::InstantPopup);
    themeButton->setMenu(themeMenu);
    themeButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    ui->menuBar->setCornerWidget(themeButton, Qt::TopRightCorner);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &MainWindow::updateThemeButton);
    updateThemeButton();

    // The menu bar lays out its corner widget only once, so make room for the longest label up front.
    int widest = 0;
    for (auto mode : {ThemeManager::Mode::System, ThemeManager::Mode::Light, ThemeManager::Mode::Dark})
    {
        themeButton->setText(ThemeManager::displayName(mode));
        widest = qMax(widest, themeButton->sizeHint().width());
    }
    themeButton->setMinimumWidth(widest);
    updateThemeButton();
}

void MainWindow::setupToolsMenu()
{
    QMenu *toolsMenu = new QMenu("Tools", this);
    toolsMenu->setObjectName("menuTools");
    ui->menuBar->insertMenu(ui->menuHelp->menuAction(), toolsMenu);

    QAction *settingsAction = toolsMenu->addAction("Settings...");
    settingsAction->setObjectName("actionSettings");
    settingsAction->setShortcut(QKeySequence::Preferences);
    settingsAction->setMenuRole(QAction::PreferencesRole); // macOS: application menu
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openSettings);
    toolsMenu->addSeparator();

    actionDemoDevice = toolsMenu->addAction("Demo device (simulated sine waves)");
    actionDemoDevice->setObjectName("actionDemoDevice");
    actionDemoDevice->setCheckable(true);
    actionDemoDevice->setToolTip("Stream simulated data without any hardware. Also available as --demo on the command line.");
    connect(actionDemoDevice, &QAction::triggered, this, [this](bool checked)
            {
                if (checked)
                    startDemo(demoRate);
                else if (demo.isOpen())
                    ui->pushButtonSerialConnect->setChecked(false);
                actionDemoDevice->setChecked(demo.isOpen());
            });
    connect(ui->pushButtonSerialConnect, &QPushButton::toggled, this, [this]()
            { actionDemoDevice->setChecked(demo.isOpen()); });
}

void MainWindow::openSettings()
{
    SettingsDialog dialog(preferences, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    applyPreferences(dialog.preferences());
    if (dialog.themeMode() != ThemeManager::instance().mode())
    {
        ThemeManager::instance().apply(dialog.themeMode());
        ThemeManager::instance().save();
    }
}

void MainWindow::applyPreferences(const AppPreferences &newPreferences)
{
    preferences = newPreferences;
    preferences.save();

    setChartRefreshRate(preferences.chartRefreshRate);
    applyOpenGl();
    applyChartEngine();
    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
        styleGraph(ui->widgetChart->graph(i));
    ui->widgetChart->replot();
}

// Experimental: draw the chart with Qt Graphs instead of QCustomPlot (see GraphsChartView).
void MainWindow::applyChartEngine()
{
#ifdef QTSM_HAS_QT_GRAPHS
    const bool useQtGraphs = preferences.chartEngine == AppPreferences::ChartEngine::QtGraphs;
    if (useQtGraphs && !graphsChartView)
    {
        graphsChartView = new GraphsChartView(this);
        graphsChartView->installEventFilter(this); // same shortcuts as the QCustomPlot chart
        if (!graphsChartView->isReady())
        {
            addLog("App >>\t Qt Graphs could not be started (" + graphsChartView->errorString() + ") - using QCustomPlot.", true);
            delete graphsChartView;
            graphsChartView = nullptr;
            return;
        }
        int row = 0, column = 0, rowSpan = 1, columnSpan = 1;
        ui->gridLayout_12->getItemPosition(ui->gridLayout_12->indexOf(ui->widgetChart), &row, &column, &rowSpan, &columnSpan);
        // Same sizing as the QCustomPlot widget, and the chart row takes the spare height
        // whichever chart is shown (otherwise the options panel below grows instead).
        graphsChartView->setSizePolicy(ui->widgetChart->sizePolicy());
        graphsChartView->setMinimumSize(ui->widgetChart->minimumSize());
        ui->gridLayout_12->setRowStretch(row, 1);
        ui->gridLayout_12->addWidget(graphsChartView, row, column, rowSpan, columnSpan);

        // Clear, show/hide graphs, legend... replot the hidden QCustomPlot; show the result.
        connect(ui->widgetChart, &QCustomPlot::afterReplot, graphsChartView, [this]()
                {
                    if (graphsChartView->isVisible())
                        graphsChartView->sync(ui->widgetChart);
                });
        connect(graphsChartView, &GraphsChartView::autoTrackOffRequested, this, [this]()
                { ui->checkBoxAutoTrack->setChecked(false); });
        connect(graphsChartView, &GraphsChartView::autoTrackToggleRequested, ui->checkBoxAutoTrack, &QCheckBox::toggle);
        connect(graphsChartView, &GraphsChartView::contextMenuRequested, this, [this](const QPoint &globalPos)
                {
                    QMenu menu(this);
                    menu.addAction("Fit all data", this, [this]()
                                   {
                                       ui->widgetChart->rescaleAxes(true);
                                       ui->widgetChart->yAxis->scaleRange(1.20);
                                       graphsChartView->sync(ui->widgetChart);
                                   });
                    menu.addSeparator();
                    menu.addAction("Show all graphs", this, &MainWindow::on_showAllGraphs);
                    menu.addAction("Hide all graphs", this, &MainWindow::on_hideAllGraphs);
                    menu.exec(globalPos);
                });
    }

    if (graphsChartView)
    {
        graphsChartView->setVisible(useQtGraphs);
        graphsChartView->applyTheme(preferences.lineQuality == AppPreferences::LineQuality::Fast);
        graphsChartView->setLegendVisible(ui->checkBoxShowLegend->isChecked());
    }
    ui->widgetChart->setVisible(!useQtGraphs || !graphsChartView);
    requestChartRefresh();
#endif
}

// Experimental: let QCustomPlot draw through OpenGL. Falls back to software drawing if no context.
void MainWindow::applyOpenGl()
{
    if (ui->widgetChart->openGl() == preferences.openGl)
        return;

    ui->widgetChart->setOpenGl(preferences.openGl, 8); // 8x multisampling for smooth lines
    if (preferences.openGl && !ui->widgetChart->openGl())
        addLog("App >>\t OpenGL could not be started - the chart uses normal drawing.", true);
}

void MainWindow::setupToolBar()
{
    QToolBar *toolBar = addToolBar("Main");
    toolBar->setObjectName("mainToolBar");
    toolBar->setMovable(false);
    toolBar->setIconSize(QSize(20, 20));
    toolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    actionConnect = toolBar->addAction("Connect");
    actionConnect->setObjectName("actionToolbarConnect");
    actionConnect->setCheckable(true);
    actionConnect->setToolTip("Connect to the device selected in the Serial COM tab");
    connect(actionConnect, &QAction::triggered, this, [this](bool checked)
            {
                ui->tabWidgetControlSection->setCurrentIndex(TAB_INDEX::SERIAL_USB);
                ui->pushButtonSerialConnect->setChecked(checked);
                updateToolBar(); // connecting may have failed
            });
    connect(ui->pushButtonSerialConnect, &QPushButton::toggled, this, &MainWindow::updateToolBar);

    toolBar->addSeparator();

    actionPause = toolBar->addAction("Pause");
    actionPause->setObjectName("actionToolbarPause");
    actionPause->setCheckable(true);
    actionPause->setToolTip("Freeze the chart while recording continues (Space)");
    connect(actionPause, &QAction::triggered, pushButtonPauseChart, &QPushButton::setChecked);
    connect(pushButtonPauseChart, &QPushButton::toggled, this, &MainWindow::updateToolBar);

    actionClear = toolBar->addAction("Clear");
    actionClear->setObjectName("actionToolbarClear");
    actionClear->setToolTip("Clear the chart and tables");
    connect(actionClear, &QAction::triggered, ui->pushButtonClearAll, &QPushButton::click);

    toolBar->addSeparator();

    actionSaveLog = toolBar->addAction("Save log");
    actionSaveLog->setToolTip("Save the received text to a file");
    connect(actionSaveLog, &QAction::triggered, ui->actionSave_As, &QAction::trigger);

    actionExportImage = toolBar->addAction("Export chart");
    actionExportImage->setToolTip("Save the chart as PNG, JPG, BMP or PDF");
    connect(actionExportImage, &QAction::triggered, this, &MainWindow::on_actionImage_triggered);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &MainWindow::updateToolBar);
    updateToolBar();
}

void MainWindow::updateToolBar()
{
    const QColor color = ThemeManager::instance().colors().text;
    const bool connected = ui->pushButtonSerialConnect->isChecked();

    {
        const QSignalBlocker blockConnect(actionConnect);
        actionConnect->setChecked(connected);
    }
    actionConnect->setText(connected ? "Disconnect" : "Connect");
    actionConnect->setIcon(Icons::make(connected ? Icons::Shape::Disconnect : Icons::Shape::Connect, connected ? ThemeManager::instance().colors().accentText : color));

    const bool paused = pushButtonPauseChart->isChecked();
    {
        const QSignalBlocker blockPause(actionPause);
        actionPause->setChecked(paused);
    }
    actionPause->setText(paused ? "Resume" : "Pause");
    actionPause->setIcon(Icons::make(paused ? Icons::Shape::Play : Icons::Shape::Pause, paused ? ThemeManager::instance().colors().accentText : color));
    pushButtonPauseChart->setIcon(Icons::make(paused ? Icons::Shape::Play : Icons::Shape::Pause, paused ? ThemeManager::instance().colors().accentText : color));

    actionClear->setIcon(Icons::make(Icons::Shape::Clear, color));
    actionSaveLog->setIcon(Icons::make(Icons::Shape::Save, color));
    actionExportImage->setIcon(Icons::make(Icons::Shape::Image, color));
}

void MainWindow::updateThemeButton()
{
    const auto &theme = ThemeManager::instance();
    const Icons::Shape shape = theme.mode() == ThemeManager::Mode::System ? Icons::Shape::Auto
                               : theme.colors().dark                     ? Icons::Shape::Moon
                                                                         : Icons::Shape::Sun;
    themeButton->setIcon(Icons::make(shape, theme.colors().text));
    themeButton->setText(ThemeManager::displayName(theme.mode()));
    themeButton->setToolTip("Theme: " + ThemeManager::displayName(theme.mode()) + " (click to change)");

    for (QAction *action : themeActions->actions())
        action->setChecked(ThemeManager::Mode(action->data().toInt()) == theme.mode());
}

QColor MainWindow::legendTextColor(bool graphVisible) const
{
    const auto &colors = ThemeManager::instance().colors();
    return graphVisible ? colors.text : colors.mutedText;
}

void MainWindow::styleGraph(QCPGraph *graph)
{
    const auto &theme = ThemeManager::instance();
    const bool fast = preferences.lineQuality == AppPreferences::LineQuality::Fast;
    QPen pen(theme.seriesColor(graph->property("colorIndex").toInt()), fast ? 1.0 : 2.0);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(fast ? Qt::BevelJoin : Qt::RoundJoin);
    graph->setPen(pen);
    // Optional small dots on the data points (off by default - issue #11 found the old random markers too heavy).
    const bool markers = checkBoxShowPointMarkers && checkBoxShowPointMarkers->isChecked();
    graph->setScatterStyle(markers ? QCPScatterStyle(QCPScatterStyle::ssDisc, fast ? 3.0 : 4.0) : QCPScatterStyle(QCPScatterStyle::ssNone));
    graph->setAntialiased(!fast);

    QPen selected(theme.colors().text, 2.0, Qt::DashLine);
    graph->selectionDecorator()->setPen(selected);
}

void MainWindow::applyTheme()
{
    const auto &colors = ThemeManager::instance().colors();
    QCustomPlot *plot = ui->widgetChart;

    plot->setBackground(colors.chartBackground);
    plot->axisRect()->setBackground(colors.chartBackground);

    for (QCPAxis *axis : plot->axisRect()->axes())
    {
        axis->setBasePen(QPen(colors.chartAxis, 1));
        axis->setTickPen(QPen(colors.chartAxis, 1));
        axis->setSubTickPen(QPen(colors.chartAxis, 1));
        axis->setTickLabelColor(colors.mutedText);
        axis->setLabelColor(colors.mutedText);
        axis->grid()->setPen(QPen(colors.chartGrid, 1));
        axis->grid()->setSubGridVisible(false);
        axis->grid()->setZeroLinePen(QPen(colors.chartAxis, 1));
    }

    QColor legendBackground = colors.chartBackground;
    legendBackground.setAlpha(225);
    plot->legend->setBrush(legendBackground);
    plot->legend->setBorderPen(QPen(colors.border));
    plot->legend->setSelectedBorderPen(QPen(colors.accent));
    plot->legend->setTextColor(colors.text);
    plot->legend->setSelectedTextColor(colors.accent);

    for (auto i = 0; i < plot->graphCount(); ++i)
    {
        styleGraph(plot->graph(i));
        if (auto *item = plot->legend->itemWithPlottable(plot->graph(i)))
            item->setTextColor(legendTextColor(plot->graph(i)->visible()));
    }

    if (sampleMarker)
        sampleMarker->setPen(QPen(colors.accent, 1));

    if (phaseTracer != nullptr)
    {
        phaseTracer->setPen(QPen(colors.warning, 1.5));
        phaseTracer->setBrush(colors.warning);
    }

    ui->textBrowserLogs->setColors(colors.currentLine, colors.gutter, colors.gutterText);
#ifdef QTSM_HAS_QT_GRAPHS
    if (graphsChartView)
        graphsChartView->applyTheme(preferences.lineQuality == AppPreferences::LineQuality::Fast);
#endif
    on_highlighLog(ui->lineEditHighlight->text());
    plot->replot();
}

void MainWindow::setChartPaused(bool paused)
{
    chartPaused = paused;
    pushButtonPauseChart->setText(paused ? "Resume" : "Pause");

    if (!paused)
        ui->widgetChart->replot(); // auto-track jumps back to live data
}

void MainWindow::scrollChartHistory(int valueMs)
{
    if (updatingHistoryScrollBar)
        return;

    if (!chartPaused)
        pushButtonPauseChart->setChecked(true);

    const double size = ui->widgetChart->xAxis->range().size();
    ui->widgetChart->xAxis->setRange(valueMs / 1000.0, valueMs / 1000.0 + size);
    ui->widgetChart->replot();
}

// Scroll bar covers all recorded data; its page is the visible time window (milliseconds).
void MainWindow::updateHistoryScrollBar()
{
    QCPRange dataRange;
    bool haveData = false;
    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
    {
        bool found = false;
        const QCPRange keys = ui->widgetChart->graph(i)->getKeyRange(found);
        if (!found)
            continue;
        dataRange = haveData ? QCPRange(qMin(dataRange.lower, keys.lower), qMax(dataRange.upper, keys.upper)) : keys;
        haveData = true;
    }

    const QCPRange view = ui->widgetChart->xAxis->range();
    updatingHistoryScrollBar = true;
    if (haveData)
    {
        const int minimum = qRound(qMin(dataRange.lower, view.lower) * 1000.0);
        const int maximum = qRound(qMax(dataRange.upper - view.size(), view.lower) * 1000.0);
        scrollBarChartHistory->setRange(minimum, qMax(minimum, maximum));
        scrollBarChartHistory->setPageStep(qMax(1, qRound(view.size() * 1000.0)));
        scrollBarChartHistory->setSingleStep(qMax(1, qRound(view.size() * 100.0)));
        scrollBarChartHistory->setValue(qRound(view.lower * 1000.0));
    }
    else
        scrollBarChartHistory->setRange(0, 0);
    updatingHistoryScrollBar = false;
}

void MainWindow::setupTable()
{
    ui->tableWidgetParsedData->clear();
    ui->tableWidgetParsedData->setContextMenuPolicy(Qt::ContextMenuPolicy::CustomContextMenu);
    const QStringList parsedDataHeaders = {"Name", "Value", "Min", "Max", "Mean", "Count", "Rate [Hz]"};
    ui->tableWidgetParsedData->setColumnCount(parsedDataHeaders.count());
    for (auto column = 0; column < parsedDataHeaders.count(); ++column)
        ui->tableWidgetParsedData->setHorizontalHeaderItem(column, new QTableWidgetItem(parsedDataHeaders[column]));

    // Samples: a browser of the data the chart holds (no copy - see ChartDataModel).
    chartDataModel.setPlot(ui->widgetChart);
    ui->tableWidgetLogTable->setModel(&chartDataModel);
    ui->tableWidgetLogTable->setSortingEnabled(false); // always in time order, like the chart
    ui->tableWidgetLogTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed); // no per-row size measuring
    ui->tableWidgetLogTable->verticalHeader()->setDefaultSectionSize(ui->tableWidgetLogTable->fontMetrics().height() + 6);
    connect(&chartDataModel, &ChartDataModel::columnsChanged, this, [this]()
            {
                if (ui->checkBoxAutoSizeColumnsLogTable->isChecked())
                    ui->tableWidgetLogTable->resizeColumnsToContents();
            });
    // Clear, load, show/hide... all end in a replot; the table follows while it is shown.
    connect(ui->widgetChart, &QCustomPlot::afterReplot, this, &MainWindow::refreshSamplesTable);
    connect(ui->tabWidgetTableView, &QTabWidget::currentChanged, this, &MainWindow::refreshSamplesTable);

    // Linked with the chart: the current row is marked on it, double-click shows that time.
    connect(ui->tableWidgetLogTable->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex &current)
            { showSampleMarker(current.isValid() ? chartDataModel.keyAt(current.row()) : std::numeric_limits<double>::quiet_NaN()); });
    connect(&chartDataModel, &QAbstractItemModel::modelReset, this, [this]()
            { showSampleMarker(std::numeric_limits<double>::quiet_NaN()); });
    connect(ui->tableWidgetLogTable, &QTableView::doubleClicked, this, [this](const QModelIndex &index)
            { showChartAtTime(chartDataModel.keyAt(index.row())); });
    connect(ui->pushButtonSamplesGoToChart, &QPushButton::clicked, this, &MainWindow::goToChartViewInSamples);
}

namespace
{
    // Widgets whose state is saved between sessions. Order matters on load:
    // some toggles reset other widgets (e.g. auto logging clears the file name).
    const QStringList persistentWidgets = {
    "comboBoxLogFormat", // before the log file name, it sets the extension
    "checkBoxAppendDate", "checkBoxAutoLogging", "checkBoxAutoReconnect", "checkBoxAutoRefresh",
    "checkBoxAutoRescaleY", "checkBoxAutoSaveBuffer", "checkBoxAutoScrollLogTable",
    "checkBoxAutoSizeColumnsLogTable", "checkBoxAutoTrack", "checkBoxClearRAMOnReset", "checkBoxDTR",
    "checkBoxEnableTracer", "checkBoxRAMClearChart",
    "checkBoxScrollToButtom", "checkBoxSendKey", "checkBoxShowControlChars",
    "checkBoxSimplifyLog", "checkBoxTableAutoResize", "checkBoxTruncateFileOnSave",
    "checkBoxWrapText", "comboBoxAddTextMode",
    "comboBoxClockSource", "comboBoxDataBits", "comboBoxExternalTimeFormat",
    "comboBoxFlowControl", "comboBoxGraphDisplayMode", "comboBoxLineEnding",
    "comboBoxLoggingMode", "comboBoxMessagesDisplayMode", "comboBoxParity",
    "comboBoxRAMLoadMode", "comboBoxRAMSaveMode", "comboBoxSerialReadMode",
    "comboBoxStopBits", "comboBoxTextProcessing", "comboBoxTracerStyle",
    "comboBoxUDPReceiveMode", "comboBoxUDPSendMode", "lineEditCustomParsingRules",
    "lineEditExternalClockLabel", "lineEditSaveFileName",
    "lineEditSaveLogPath", "lineEditUDPTargetIP", "pushButtonEnablePlot",
    "spinBoxMaxGraphs", "spinBoxMaxLines",
    "spinBoxMaxTimeRange", "spinBoxProcessingDelay", "spinBoxRepeatInterval",
    "spinBoxRemoveOldLabels", "spinBoxScrollingTimeRange", "spinBoxUDPReceivePort",
    "spinBoxUDPTargetPort", "tabWidgetControlSection", "tabWidgetTableView",
    "lineEditOrientationRoll", "lineEditOrientationPitch", "lineEditOrientationYaw", "checkBoxOrientationRadians",
    "checkBoxShowPointMarkers"};

    QSettings appSettings()
    {
        return QSettings(QSettings::IniFormat, QSettings::UserScope, "QtSerialMonitor", "QtSerialMonitor");
    }

    // Settings from versions <= 1.6 stored sizes as "width height" strings.
    QList<int> legacySizes(const QSettings &settings, const QString &key)
    {
        QList<int> sizes;
        for (const auto &part : settings.value(key).toString().split(' ', Qt::SkipEmptyParts))
            sizes.append(part.toInt());
        return sizes;
    }
}

void MainWindow::settingsLoadAll()
{
    QSettings settings = appSettings();

    if (settings.value("Info/version").toString() != VERSION)
        on_printIntroChangelog();

    // ----- Window and splitter layout ----- //
    if (settings.contains("layout/windowGeometry"))
        restoreGeometry(settings.value("layout/windowGeometry").toByteArray());
    else if (const auto size = legacySizes(settings, "layout/windowSize.size"); size.count() == 2)
        resize(size[0], size[1]);

    for (QSplitter *splitter : {ui->splitterReceivedData, ui->splitterGraphTable})
    {
        const QString key = "layout/" + splitter->objectName();
        if (settings.contains(key + ".state"))
            splitter->restoreState(settings.value(key + ".state").toByteArray());
        else if (const auto sizes = legacySizes(settings, key + ".sizes"); sizes.count() == 2)
            splitter->setSizes(sizes);
    }

    ui->toolButtonAdvancedGraphMenu->setArrowType(ui->splitterGraphTable->sizes().last() > 0 ? Qt::DownArrow : Qt::UpArrow);

    // ----- Send history ----- //
    commandHistory.setItems(settings.value("data/comboBoxSendHistory").toString().split('\n', Qt::SkipEmptyParts));
    ui->comboBoxSend->addItems(commandHistory.items());
    ui->comboBoxSend->lineEdit()->clear();
    macroBar->load(settings);

    // ----- Widgets ----- //
    WidgetSettings::load(settings, this, persistentWidgets);

    // The log format was not saved before 2.0.0: take it from the file name, so CSV never goes into a .txt log.
    if (!settings.contains("GUI_Elements/comboBoxLogFormat.currentIndex") && ui->lineEditSaveFileName->text().endsWith(".txt", Qt::CaseInsensitive))
        ui->comboBoxLogFormat->setCurrentIndex(ui->comboBoxLogFormat->findText(".txt"));

    // Baud rate is saved as the number, so typed-in custom rates survive a restart.
    // Older versions saved the list position.
    if (settings.contains("GUI_Elements/comboBoxBaudRates.text"))
        ui->comboBoxBaudRates->setCurrentText(settings.value("GUI_Elements/comboBoxBaudRates.text").toString());
    else if (const int index = settings.value("GUI_Elements/comboBoxBaudRates.currentIndex", -1).toInt(); index >= 0 && index < ui->comboBoxBaudRates->count())
        ui->comboBoxBaudRates->setCurrentIndex(index);

}

void MainWindow::settingsSaveAll()
{
    QSettings settings = appSettings();

    settings.setValue("Info/version", VERSION);

    settings.setValue("layout/windowGeometry", saveGeometry());
    settings.remove("layout/windowSize.size");
    for (QSplitter *splitter : {ui->splitterReceivedData, ui->splitterGraphTable})
    {
        const QString key = "layout/" + splitter->objectName();
        settings.setValue(key + ".state", splitter->saveState());
        settings.remove(key + ".sizes");
    }

    settings.setValue("data/comboBoxSendHistory", commandHistory.items().join('\n'));
    macroBar->save(settings);

    WidgetSettings::save(settings, this, persistentWidgets);
    settings.setValue("GUI_Elements/comboBoxBaudRates.text", ui->comboBoxBaudRates->currentText());

    settings.sync();
}

namespace
{
    enum ParsedDataColumn { Name, Value, Min, Max, Mean, Count, Rate, ColumnCount };
}

void MainWindow::processTable(QStringList labels, QList<double> values, QList<long> timeStamps)
{
    // Missing-sample counter for each row is kept in the label item's UserRole.
    auto *table = ui->tableWidgetParsedData;
    QHash<QString, int> rowOfLabel;
    for (auto row = 0; row < table->rowCount(); ++row)
        rowOfLabel.insert(table->item(row, Name)->text(), row);

    const auto count = qMin(labels.count(), values.count());
    for (auto i = 0; i < count; ++i)
    {
        int row = rowOfLabel.value(labels[i], -1);
        if (row < 0)
        {
            row = table->rowCount();
            table->insertRow(row);
            table->setItem(row, Name, new QTableWidgetItem(labels[i]));
            for (int column = Value; column < ColumnCount; ++column)
            {
                auto *item = new QTableWidgetItem();
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                table->setItem(row, column, item);
            }
            rowOfLabel.insert(labels[i], row);
            parsedDataRowsChanged = true;
        }

        channelStats[labels[i]].add(values[i], i < timeStamps.count() ? timeStamps[i] : 0);
        table->item(row, Name)->setData(Qt::UserRole, 0);
    }

    const int removeThreshold = ui->spinBoxRemoveOldLabels->value();
    if (removeThreshold > 0)
    {
        for (auto row = table->rowCount() - 1; row >= 0; --row) // backwards - rows may be removed
        {
            QTableWidgetItem *labelItem = table->item(row, Name);
            if (labels.contains(labelItem->text()))
                continue;

            const int missing = labelItem->data(Qt::UserRole).toInt() + 1;
            if (missing > removeThreshold)
            {
                channelStats.remove(labelItem->text());
                table->removeRow(row);
                parsedDataRowsChanged = true;
            }
            else
                labelItem->setData(Qt::UserRole, missing);
        }
    }

    // Cell texts and column widths are updated on the refresh tick, not per batch
    // (setting every cell and resizing per batch was ~15% of the GUI thread at 1000 lines/s).
    parsedDataDirty = true;
    requestChartRefresh();
}

void MainWindow::refreshParsedDataTable()
{
    parsedDataDirty = false;
    auto *table = ui->tableWidgetParsedData;

    for (auto row = 0; row < table->rowCount(); ++row)
    {
        const auto it = channelStats.constFind(table->item(row, Name)->text());
        if (it == channelStats.constEnd() || it->count == 0)
            continue;
        table->item(row, Value)->setText(QString::number(it->last));
        table->item(row, Min)->setText(QString::number(it->min));
        table->item(row, Max)->setText(QString::number(it->max));
        table->item(row, Mean)->setText(QString::number(it->mean));
        table->item(row, Count)->setText(QString::number(it->count));
        table->item(row, Rate)->setText(it->rateHz() > 0 ? QString::number(it->rateHz(), 'f', 1) : QString());
    }

    // Resize when rows change, otherwise at most once per second (values change width slowly).
    if (ui->checkBoxTableAutoResize->isChecked() && (parsedDataRowsChanged || !parsedDataResizeClock.isValid() || parsedDataResizeClock.elapsed() > 1000))
    {
        table->resizeColumnsToContents();
        table->resizeRowsToContents();
        parsedDataResizeClock.start();
        parsedDataRowsChanged = false;
    }
}

// Min / max / mean / count / rate start over; the table keeps its rows and last values.
void MainWindow::resetChannelStatistics()
{
    channelStats.clear();
    auto *table = ui->tableWidgetParsedData;
    for (auto row = 0; row < table->rowCount(); ++row)
        for (int column : {Min, Max, Mean, Count, Rate})
            if (auto *item = table->item(row, column))
                item->setText(QString());
}

void MainWindow::clearParsedDataTable()
{
    ui->tableWidgetParsedData->clearContents();
    ui->tableWidgetParsedData->setRowCount(0);
    channelStats.clear();
}

void MainWindow::showSampleMarker(double key)
{
    if (std::isnan(key))
    {
        if (!sampleMarker || !sampleMarker->visible())
            return;
        sampleMarker->setVisible(false);
    }
    else
    {
        if (!sampleMarker)
        {
            sampleMarker = new QCPItemStraightLine(ui->widgetChart);
            sampleMarker->setObjectName("sampleMarker");
            sampleMarker->setSelectable(false);
            sampleMarker->setPen(QPen(ThemeManager::instance().colors().accent, 1));
        }
        sampleMarker->point1->setCoords(key, 0);
        sampleMarker->point2->setCoords(key, 1);
        sampleMarker->setVisible(true);
    }
    ui->widgetChart->replot(); // also updates the Qt Graphs chart
}

void MainWindow::showChartAtTime(double key)
{
    if (std::isnan(key))
        return;
    ui->checkBoxAutoTrack->setChecked(false); // stay there instead of following live data
    const double width = ui->widgetChart->xAxis->range().size();
    ui->widgetChart->xAxis->setRange(key - width / 2, key + width / 2);
    ui->widgetChart->replot();
}

void MainWindow::goToChartViewInSamples()
{
    const int row = chartDataModel.rowForKey(ui->widgetChart->xAxis->range().lower);
    if (row >= chartDataModel.rowCount())
        return;
    ui->checkBoxAutoScrollLogTable->setChecked(false); // would jump back to the newest row
    const QModelIndex index = chartDataModel.index(row, 0);
    ui->tableWidgetLogTable->setCurrentIndex(index);
    ui->tableWidgetLogTable->scrollTo(index, QAbstractItemView::PositionAtTop);
}

void MainWindow::refreshSamplesTable()
{
    if (!ui->tableWidgetLogTable->isVisible())
        return; // caught up when shown

    const int rowsBefore = chartDataModel.rowCount();
    chartDataModel.refresh();

    // scrollToBottom() re-lays out the whole view, so only when rows were added (at most once per chart refresh).
    if (ui->checkBoxAutoScrollLogTable->isChecked() && !chartPaused && chartDataModel.rowCount() != rowsBefore)
        ui->tableWidgetLogTable->scrollToBottom();
}

void MainWindow::on_printIntroChangelog()
{
    ui->pushButtonTextLogToggle->setChecked(false);
    ui->textBrowserLogs->appendPlainText(INTRO_TEXT);
    ui->textBrowserLogs->appendPlainText("\n" CHANGELOG_TEXT);
}

void MainWindow::on_comboBoxSendReturnPressedSlot()
{
    sendMessageLineEdit();
}

// Sends to every open connection (serial/demo and UDP). Returns false if nothing is connected.
bool MainWindow::sendText(const QString &text)
{
    bool sent = false;

    if (serial.isOpen() || demo.isOpen())
    {
        sendSerial(text);
        sent = true;
    }
    if (networkUDP.isOpen())
    {
        sendUDPDatagram(text);
        sent = true;
    }

    if (!sent)
        addLog("App >>\t Not connected - nothing was sent.", true);
    else if (ui->comboBoxMessagesDisplayMode->currentIndex() == 0)
        addLog("\n >> " + text, ui->comboBoxAddTextMode->currentIndex());

    return sent;
}

void MainWindow::sendMessageLineEdit()
{
    const QString text = ui->comboBoxSend->currentText();
    sendText(text);
    addToCommandHistory(text);
    ui->comboBoxSend->setCurrentText("");
}

void MainWindow::addToCommandHistory(const QString &text)
{
    commandHistory.add(text);
    const QSignalBlocker blocker(ui->comboBoxSend);
    ui->comboBoxSend->clear();
    ui->comboBoxSend->addItems(commandHistory.items()); // most recent first
    ui->comboBoxSend->setCurrentIndex(-1);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    // Shell-like Up/Down history in the send box.
    if ((watched == ui->comboBoxSend || watched == ui->comboBoxSend->lineEdit()) && event->type() == QEvent::KeyPress)
    {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        QLineEdit *edit = ui->comboBoxSend->lineEdit();
        if (keyEvent->key() == Qt::Key_Up)
        {
            edit->setText(commandHistory.older(edit->text()));
            return true;
        }
        if (keyEvent->key() == Qt::Key_Down)
        {
            edit->setText(commandHistory.newer(edit->text()));
            return true;
        }
    }

    // Text view: Alt jumps to the newest line; in send-keys mode every typed key is sent.
    // Handled here, not when the key bubbles up: Qt 6.8's QGroupBox swallows Space on the way.
    if (watched == ui->textBrowserLogs && event->type() == QEvent::KeyPress)
    {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Alt)
        {
            ui->textBrowserLogs->verticalScrollBar()->setValue(ui->textBrowserLogs->verticalScrollBar()->maximum());
            return true;
        }
        const bool isEditingShortcut = keyEvent->matches(QKeySequence::Copy) || keyEvent->matches(QKeySequence::SelectAll);
        if (ui->checkBoxSendKey->isChecked() && !keyEvent->text().isEmpty() && !isEditingShortcut)
        {
            sendText(keyEvent->text());
            return true;
        }
    }

    bool isChart = watched == ui->widgetChart;
#ifdef QTSM_HAS_QT_GRAPHS
    isChart = isChart || (graphsChartView && watched == graphsChartView);
#endif
    if (isChart && event->type() == QEvent::KeyPress)
    {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->modifiers() == Qt::NoModifier && !keyEvent->isAutoRepeat() && handleChartShortcut(keyEvent->key()))
            return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::setRepeatSend(bool enabled)
{
    if (!enabled)
    {
        repeatSendTimer.stop();
        return;
    }

    repeatSendText = ui->comboBoxSend->currentText();
    if (!sendText(repeatSendText)) // not connected - don't start
    {
        checkBoxRepeatSend->setChecked(false);
        return;
    }
    addToCommandHistory(repeatSendText);
    ui->comboBoxSend->setCurrentText(repeatSendText);
    repeatSendTimer.start(spinBoxRepeatInterval->value());
}


// Auto-scroll X and rescale Y
void MainWindow::on_chartBeforeReplotSlot()
{
    updateChartRanges();
}

// Auto-scroll X and rescale Y. Runs before every QCustomPlot redraw and on each refresh tick with Qt Graphs.
void MainWindow::updateChartRanges()
{
    static bool isChartEmpty = false;
    if (ui->widgetChart->graphCount() > 0 && isChartEmpty == true)
    {
        isChartEmpty = false;
        ui->widgetChart->rescaleAxes(); // center plot if new graphs added to empty chart
    }
    else if (ui->widgetChart->graphCount() == 0)
    {
        isChartEmpty = true;
    }

    if (ui->checkBoxAutoTrack->isChecked() && !chartPaused && ui->widgetChart->graphCount() > 0)
    {
        if (parser.getListTimeStamp().count() > 0)
        {
            ui->widgetChart->xAxis->setRange((parser.getListTimeStamp().last() / 1000.0) + (ui->spinBoxScrollingTimeRange->value() * 0.05),
                                             ui->spinBoxScrollingTimeRange->value(), Qt::AlignRight);
        }

        if (ui->checkBoxAutoRescaleY->isChecked())
        {
            bool atLeastOneGraphVisible = false, atLeastOneGraphIsNotFlat = false;

            for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
            {
                if (ui->widgetChart->graph(i)->visible())
                {
                    atLeastOneGraphVisible = true;

                    bool foundRange = false;
                    QCPRange valueRange = ui->widgetChart->graph(i)->data().data()->valueRange(foundRange);

                    if (foundRange == true && abs(valueRange.upper - valueRange.lower) >= 0.1)
                        atLeastOneGraphIsNotFlat = true;
                }
            }

            if (atLeastOneGraphVisible && atLeastOneGraphIsNotFlat)
            {
                ui->widgetChart->yAxis->rescale(true);
                ui->widgetChart->yAxis->scaleRange(1.20); // leave some space at the top and bottom of the chart
            }
        }
    }
}

void MainWindow::on_chartContextMenuRequest(QPoint pos) // right click on chart
{
    QMenu *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    if (ui->widgetChart->legend->selectTest(pos, false) >= 0) // context menu on legend requested
    {
        on_clearGraphSelection();

        for (auto i = 0; i < ui->widgetChart->legend->itemCount(); ++i)
        {
            if (ui->widgetChart->legend->item(i)->selectTest(pos, false) >= 0)
            {
                ui->widgetChart->legend->item(i)->setSelected(true);
                menu->addAction("Show exclusively", this, SLOT(on_showSelectedGraphExclusively()));

                if (ui->widgetChart->graph(i)->visible())
                    menu->addAction("Hide graph", this, SLOT(on_hideSelectedGraph()));
                else
                    menu->addAction("Show graph", this, SLOT(on_showSelectedGraph()));
            }
        }
    }
    else
    {
        for (auto i = 0; i < ui->widgetChart->legend->itemCount(); ++i) // context menu requested eslewhere on the graph
        {
            if (ui->widgetChart->legend->item(i)->selected())
            {
                menu->addAction("Show exclusively", this, SLOT(on_showSelectedGraphExclusively()));

                if (ui->widgetChart->graph(i)->visible())
                    menu->addAction("Hide graph", this, SLOT(on_hideSelectedGraph()));
                else
                    menu->addAction("Show graph", this, SLOT(on_showSelectedGraph()));
            }
        }
    }

    if (ui->widgetChart->graphCount() > 0)
    {
        menu->addAction("Show all graphs", this, SLOT(on_showAllGraphs()));
        menu->addAction("Hide all graphs", this, SLOT(on_hideAllGraphs()));
    }

    menu->popup(ui->widgetChart->mapToGlobal(pos));
    ui->widgetChart->replot();
}

void MainWindow::on_showSelectedGraphExclusively()
{
    on_hideAllGraphs();

    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
    {
        if (ui->widgetChart->graph(i)->selected() || ui->widgetChart->legend->item(i)->selected())
        {
            ui->widgetChart->graph(i)->setVisible(true);
            ui->widgetChart->legend->item(i)->setTextColor(legendTextColor(true));
            ui->widgetChart->replot();

            return;
        }
    }
}

void MainWindow::on_showAllGraphs()
{
    for (auto i = 0; i < ui->widgetChart->legend->itemCount(); ++i)
    {
        ui->widgetChart->graph(i)->setVisible(true);
        ui->widgetChart->legend->item(i)->setTextColor(legendTextColor(true));
    }

    ui->widgetChart->replot();
}

void MainWindow::on_clearGraphSelection()
{
    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
    {
        ui->widgetChart->legend->item(i)->setSelected(false);
    }
}

void MainWindow::on_hideSelectedGraph()
{
    for (auto i = 0; i < ui->widgetChart->legend->itemCount(); ++i)
    {
        if (ui->widgetChart->legend->item(i)->selected())
        {
            ui->widgetChart->graph(i)->setVisible(false);
            ui->widgetChart->legend->item(i)->setTextColor(legendTextColor(false));
        }
    }

    on_clearGraphSelection();
    ui->widgetChart->replot();
}

void MainWindow::on_showSelectedGraph()
{
    for (auto i = 0; i < ui->widgetChart->legend->itemCount(); ++i)
    {
        if (ui->widgetChart->legend->item(i)->selected())
        {
            ui->widgetChart->graph(i)->setVisible(true);
            ui->widgetChart->legend->item(i)->setTextColor(legendTextColor(true));
        }
    }

    on_clearGraphSelection();
    ui->widgetChart->replot();
}

void MainWindow::on_hideAllGraphs()
{
    if (ui->widgetChart->graphCount() > 0)
    {
        for (auto i = 0; i < ui->widgetChart->legend->itemCount(); ++i)
        {
            ui->widgetChart->graph(i)->setVisible(false);
            ui->widgetChart->legend->item(i)->setTextColor(legendTextColor(false));
        }

        ui->widgetChart->replot();
    }
}

void MainWindow::on_chartMouseDoubleClickHandler(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
    {
        ui->widgetChart->rescaleAxes(true);
        ui->widgetChart->yAxis->scaleRange(1.20);
    }
    else if (event->button() == Qt::MiddleButton)
    {
        ui->checkBoxAutoTrack->setChecked(!ui->checkBoxAutoTrack->isChecked());
    }

    ui->widgetChart->replot();
}

void MainWindow::on_chartSelectionChanged()
{
    // synchronize selection of graphs with selection of corresponding legend items:
    for (int i = 0; i < ui->widgetChart->graphCount(); ++i)
    {
        QCPGraph *selectedGraph = ui->widgetChart->graph(i);
        QCPPlottableLegendItem *selectedLegendItem = ui->widgetChart->legend->itemWithPlottable(selectedGraph);

        if (selectedLegendItem->selected() || selectedGraph->selected())
        {
            selectedLegendItem->setSelected(true);
            selectedGraph->setSelection(QCPDataSelection(selectedGraph->data()->dataRange()));
            return;
        }
    }
}

void MainWindow::on_tracerShowPointValue(QMouseEvent *event)
{
    if (ui->widgetChart->graphCount() < 1)
        return;

    // Get selected graph (in my case selected means the plot is selected from the legend)
    QCPGraph *graph = nullptr;
    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
    {
        if (ui->widgetChart->graph(i)->selected())
        {
            graph = ui->widgetChart->graph(i);
            break;
        }
    }

    if (graph == nullptr)
        return;

    // Setup the item tracer
    this->phaseTracer->setGraph(graph);
    this->phaseTracer->setGraphKey(ui->widgetChart->xAxis->pixelToCoord(event->pos().x()));
    ui->widgetChart->replot();

    // **********Get the values from the item tracer's coords***********
    QPointF temp = this->phaseTracer->position->coords();

    // Show a tooltip which tells the values
    QToolTip::showText(QCursor::pos(),
                       tr("<h4>%L1</h4>"
                          "<table>"
                          "<tr>"
                          "<td>X: %L2</td>"
                          "<td>  ,  </td>"
                          "<td>Y: %L3</td>"
                          "</tr>"
                          "</table>")
                           .arg(graph->name())
                           .arg(QTime::fromMSecsSinceStartOfDay(temp.x() * 1000).toString("hh:mm:ss:zzz"))
                           .arg(QString::number(temp.y(), 'f', 5)),
                       ui->widgetChart, ui->widgetChart->rect());
}

// Activates rect mode on middle button press
void MainWindow::on_chartMousePressHandler(QMouseEvent *event)
{
    if (event->button() == Qt::MiddleButton)
        ui->widgetChart->setSelectionRectMode(QCP::srmZoom);
    else
        ui->widgetChart->setSelectionRectMode(QCP::srmNone);

    // A new drag starts here - not where the previous one ended.
    chartDragDistance = 0;
    chartDragLastX = event->pos().x();

    ui->widgetChart->replot();
}

void MainWindow::on_chartMouseMoveHandler(QMouseEvent *event)
{
    if (event->buttons() & Qt::LeftButton)
    {
        chartDragDistance += event->pos().x() - chartDragLastX;
        chartDragLastX = event->pos().x();

        if (abs(chartDragDistance) > 200) // a long horizontal drag looks at history: stop following live data
            ui->checkBoxAutoTrack->setChecked(false);
    }
    else
    {
        chartDragDistance = 0;
        chartDragLastX = event->pos().x();
    }
}

// Starts a background scan; handlePortScan() updates the list when it finishes.
void MainWindow::on_updateSerialDeviceList()
{
    portScanner.scan();
}

void MainWindow::handlePortScan(const QList<PortIdentity> &ports)
{
    knownPorts = ports;
    refreshDeviceList();

    this->radioButtonTimer->start(RADIO_BUTTON_UPDATE_SERIAL_DEVICES_ON_INTERVAL);
    ui->radioButtonDeviceUpdate->setChecked(true);

    if (waitingForReconnect)
        tryReconnect();
}

void MainWindow::refreshDeviceList()
{
    static const QString noDevicesText = "No serial devices detected :(";
    static const QString demoText = "(Demo) Simulated sine waves";

    // Wanted entries as (text, port name); the demo device is listed only while it is in use.
    QList<QPair<QString, QString>> entries;
    for (const auto &device : knownPorts)
        entries.append({"(" + device.portName + ") " + device.description, device.portName});
    if (entries.isEmpty())
        entries.append({noDevicesText, QString()});
    if (demoListed)
        entries.append({demoText, demoPortId});

    bool changed = ui->comboBoxDevices->count() != entries.count();
    for (auto i = 0; !changed && i < entries.count(); ++i)
        changed = ui->comboBoxDevices->itemText(i) != entries[i].first || ui->comboBoxDevices->itemData(i).toString() != entries[i].second;

    if (changed)
    {
        const QString previousPort = ui->comboBoxDevices->currentData().toString();

        ui->comboBoxDevices->clear();
        for (const auto &entry : entries)
            ui->comboBoxDevices->addItem(entry.first, entry.second);

        const int previousIndex = ui->comboBoxDevices->findData(previousPort);
        if (previousIndex >= 0 && !previousPort.isEmpty())
            ui->comboBoxDevices->setCurrentIndex(previousIndex);
    }
}

void MainWindow::on_pushButtonRefresh_clicked()
{
    this->addLog("App >>\t Searching for COM ports...", true);
    this->on_updateSerialDeviceList();
}

void MainWindow::addLog(QString text, bool appendAsLine)
{
    if (ui->pushButtonTextLogToggle->isChecked() == false)
    {
        QString currentDateTime = QDateTime::currentDateTime().toString("hh:mm:ss:zzz ");

        if (ui->checkBoxShowTime->isChecked())
            text = currentDateTime + text;

        // Replace control chars
        if (ui->checkBoxShowControlChars->isChecked())
            text = controlCharactersVisibleConvert(text);

        if (!appendAsLine)
        {
            int sliderPosVertical = ui->textBrowserLogs->verticalScrollBar()->value();
            int sliderPosHorizontal = ui->textBrowserLogs->horizontalScrollBar()->value();

            ui->textBrowserLogs->moveCursor(QTextCursor::MoveOperation::End, QTextCursor::MoveMode::MoveAnchor);
            ui->textBrowserLogs->insertPlainText(text);

            ui->textBrowserLogs->horizontalScrollBar()->setValue(sliderPosHorizontal);

            if (!ui->checkBoxScrollToButtom->isChecked())
                ui->textBrowserLogs->verticalScrollBar()->setValue(sliderPosVertical);
            else
                ui->textBrowserLogs->verticalScrollBar()->setValue(ui->textBrowserLogs->verticalScrollBar()->maximum());
        }
        else
        {
            ui->textBrowserLogs->appendPlainText(text);
        }
    }
}

QString MainWindow::controlCharactersVisibleConvert(QString text)
{
    QString output;
    output.reserve(text.size() * 2);

    for (auto i = 0; i < text.size(); ++i)
    {
        const QChar ch = text[i];
        if (ch == '\r')
        {
            output += "\\r";
            if (i + 1 >= text.size() || text[i + 1] != '\n')
                output += '\n'; // lone CR still breaks the line
        }
        else if (ch == '\n')
            output += "\\n\n";
        else if (ch == '\t')
            output += "\\t\t";
        else if (ch == ' ')
            output += QChar(183); // middle dot
        else
            output += ch;
    }

    return output;
}

void MainWindow::addLogBytes(QByteArray bytes, bool hexToBinary, bool appendAsLine)
{
    if (ui->pushButtonTextLogToggle->isChecked() == false)
    {
        QString currentDateTime = QDateTime::currentDateTime().toString("hh:mm:ss:zzz ");

        QString bytesText;

        if (hexToBinary == false)
            bytesText = bytes.toHex(' ');
        else
        {
            for (auto i = 0; i < bytes.size(); ++i)
                bytesText.append(QString::number(static_cast<quint8>(bytes[i]), 2).rightJustified(8, '0') + ' ');
        }

        if (ui->checkBoxShowTime->isChecked())
            bytesText = currentDateTime + bytesText;

        if (!appendAsLine)
        {
            int sliderPosVertical = ui->textBrowserLogs->verticalScrollBar()->value();
            int sliderPosHorizontal = ui->textBrowserLogs->horizontalScrollBar()->value();

            ui->textBrowserLogs->moveCursor(QTextCursor::MoveOperation::End, QTextCursor::MoveMode::MoveAnchor);
            ui->textBrowserLogs->insertPlainText(bytesText);

            ui->textBrowserLogs->horizontalScrollBar()->setValue(sliderPosHorizontal);

            if (!ui->checkBoxScrollToButtom->isChecked())
                ui->textBrowserLogs->verticalScrollBar()->setValue(sliderPosVertical);
            else
                ui->textBrowserLogs->verticalScrollBar()->setValue(ui->textBrowserLogs->verticalScrollBar()->maximum());
        }
        else
        {
            ui->textBrowserLogs->appendPlainText(bytesText);
        }
    }
}

void MainWindow::processLogWrite(QString rawLines, QStringList labelList, QList<double> dataList, QList<long> timeList, const QList<long> &arrivalTimes)
{
    // The time column uses when each line arrived - but only when times are times of day (system clock).
    const QList<long> times = ui->comboBoxClockSource->currentIndex() == 0 ? timeList : QList<long>();

    if (ui->pushButtonLogging->isChecked()) // Write log into file
    {
        if (ui->comboBoxLogFormat->currentIndex() == 1)
        {
            if (ui->comboBoxLoggingMode->currentIndex() == 0)
                fileLogger.writeLogTXTLine(rawLines, ui->checkBoxSimplifyLog->isChecked(), arrivalTimes);
            else if (ui->comboBoxLoggingMode->currentIndex() == 1)
                fileLogger.writeLogTXTParsedData(labelList, dataList, times);
        }
        else if (ui->comboBoxLogFormat->currentIndex() == 0)
        {
            fileLogger.writeLogCSV(labelList, dataList, times);
        }
    }
}

void MainWindow::connectTransport(Transport *transport, ReceivePipeline *pipeline)
{
    connect(transport, &Transport::dataReceived, pipeline, &ReceivePipeline::append);

    // Several transports may share one pipeline (serial + demo) - connect its outputs only once,
    // otherwise every line is displayed and parsed once per transport.
    connect(pipeline, &ReceivePipeline::received, this, &MainWindow::displayIncoming, Qt::UniqueConnection);
    connect(pipeline, &ReceivePipeline::linesReceived, this, &MainWindow::processIncomingLines, Qt::UniqueConnection);
}

// Everything received since the last batch - shown as it arrives.
void MainWindow::displayIncoming(const QByteArray &bytes, const QString &text)
{
    QString input = text;

    if (ui->comboBoxTextProcessing->currentIndex() == 1)
        input = input.trimmed();
    else if (ui->comboBoxTextProcessing->currentIndex() == 2)
        input = input.simplified();

    const bool appendAsLine = ui->comboBoxAddTextMode->currentIndex();

    // HEX / BIN show the raw bytes as received, not a UTF-8 round trip.
    if (ui->comboBoxFormat->currentIndex() == 0 && !input.isEmpty())
        addLog(input, appendAsLine);
    else if (ui->comboBoxFormat->currentIndex() == 1)
        addLogBytes(bytes, false, appendAsLine);
    else if (ui->comboBoxFormat->currentIndex() == 2)
        addLogBytes(bytes, true, appendAsLine);
}

// Complete lines only - a value split across two reads is never parsed in halves.
void MainWindow::processIncomingLines(const QString &lines, const QList<long> &arrivalTimes)
{
    if (lines.trimmed().isEmpty())
        return;

    parser.parse(lines, ui->comboBoxClockSource->currentIndex() == 0, ui->comboBoxClockSource->currentIndex() == 1, ui->lineEditExternalClockLabel->text(),
                 arrivalTimes); // each line keeps the time it arrived, not the time it was processed
    QStringList labelList = parser.getStringListLabels();
    QList<double> numericDataList = parser.getListNumericValues();
    QList<long> timeStamps = parser.getListTimeStamp();

    this->processChart(labelList, numericDataList, timeStamps);
    this->processLogWrite(lines, labelList, numericDataList, timeStamps, arrivalTimes);
    this->saveToRAM(labelList, numericDataList, timeStamps, ui->comboBoxRAMSaveMode->currentIndex(), lines);
    this->processTable(labelList, numericDataList, timeStamps);
    this->updateOrientation(labelList, numericDataList);
}

void MainWindow::clearGraphData(bool replot)
{
    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
    {
        ui->widgetChart->graph(i)->data().data()->clear();
    }
    hiddenGraphs.clear();

    if (replot)
        ui->widgetChart->replot();
}

void MainWindow::sendUDPDatagram(QString message)
{
    if (!networkUDP.isOpen())
    {
        addLog("App >>\t Unable to send - port closed.", true);
        return;
    }

    if (ui->comboBoxLineEnding->currentIndex() == 1)
    {
        message = message + "\n";
    }
    else if (ui->comboBoxLineEnding->currentIndex() == 2)
    {
        message = message + "\r";
    }
    else if (ui->comboBoxLineEnding->currentIndex() == 3)
    {
        message = message + "\r\n";
    }

    if (ui->comboBoxUDPSendMode->currentText().contains("Broadcast", Qt::CaseSensitivity::CaseInsensitive))
    {
        networkUDP.write(message, QHostAddress::Broadcast, ui->spinBoxUDPTargetPort->value());
    }
    else if (ui->comboBoxUDPSendMode->currentText().contains("LocalHost", Qt::CaseSensitivity::CaseInsensitive))
    {
        networkUDP.write(message, QHostAddress::LocalHost, ui->spinBoxUDPTargetPort->value());
    }
    else
    {
        networkUDP.write(message, QHostAddress(ui->lineEditUDPTargetIP->text()), ui->spinBoxUDPTargetPort->value());
    }

}

// "Show graphs" option. Labels are matched exactly: "Graph 1" != "Graph 10".
bool MainWindow::isGraphWanted(const QString &label, const QStringList &customLabels) const
{
    switch (ui->comboBoxGraphDisplayMode->currentIndex())
    {
    case 1:
        return customLabels.contains(label);
    case 2:
        return !customLabels.contains(label);
    default:
        return true;
    }
}

// Adds a graph to the chart, with its data if it was hidden by the options so far.
void MainWindow::addChartGraph(const QString &label)
{
    const HiddenGraph hidden = hiddenGraphs.take(label);
    QCPGraph *graph = ui->widgetChart->addGraph();
    graph->setName(label);
    if (hidden.data)
        graph->setData(hidden.data);

    // Colours come from the theme palette and don't change when more graphs are added.
    graph->setProperty("colorIndex", hidden.colorIndex >= 0 ? hidden.colorIndex : graphColorIndex++);
    styleGraph(graph);
    missingCount.insert(label, 0);
}

// Show graphs, Labels or Max graphs changed: graphs that don't fit any more are set aside with their data,
// the ones that fit now come back. Nothing is lost, whatever is in the parser memory.
void MainWindow::applyGraphOptions()
{
    const QStringList customLabels = customGraphLabels();
    const int maxGraphs = ui->spinBoxMaxGraphs->value();

    QList<QCPGraph *> unwanted;
    int shown = 0;
    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
    {
        QCPGraph *graph = ui->widgetChart->graph(i);
        if (isGraphWanted(graph->name(), customLabels) && shown < maxGraphs)
            ++shown;
        else
            unwanted.append(graph);
    }
    for (QCPGraph *graph : unwanted)
    {
        hiddenGraphs.insert(graph->name(), {graph->data(), graph->property("colorIndex").toInt(), hiddenGraphOrder++});
        missingCount.remove(graph->name());
        if (phaseTracer != nullptr && phaseTracer->graph() == graph)
            phaseTracer->setGraph(nullptr);
        ui->widgetChart->removeGraph(graph);
    }

    QStringList labels = hiddenGraphs.keys();
    std::sort(labels.begin(), labels.end(), [this](const QString &a, const QString &b)
              {
                  // Graphs that were on the chart before come back first, then the others as they appeared.
                  const HiddenGraph &first = hiddenGraphs[a], &second = hiddenGraphs[b];
                  if ((first.colorIndex >= 0) != (second.colorIndex >= 0))
                      return first.colorIndex >= 0;
                  return first.colorIndex >= 0 ? first.colorIndex < second.colorIndex : first.order < second.order;
              });
    for (const QString &label : labels)
        if (ui->widgetChart->graphCount() < maxGraphs && isGraphWanted(label, customLabels))
            addChartGraph(label);

    chartDataModel.invalidate();
    requestChartRefresh();
    ui->widgetChart->replot();
}

void MainWindow::processChart(QStringList labelList, QList<double> numericDataList, QList<long> timeStampsList)
{
    if (timeStampsList.count() == 0 || labelList.count() == 0 || numericDataList.count() == 0 || ui->pushButtonEnablePlot->isChecked())
        return;

    // Data older than the newest table row (e.g. an external clock that restarted) is not a plain append.
    if (*std::min_element(timeStampsList.cbegin(), timeStampsList.cend()) / 1000.0 < chartDataModel.lastKey())
        chartDataModel.invalidate();

    QSet<QString> charted;
    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
        charted.insert(ui->widgetChart->graph(i)->name());

    const QStringList customLabels = customGraphLabels();
    for (const QString &label : labelList)
    {
        if (charted.contains(label))
            continue;
        if (isGraphWanted(label, customLabels) && ui->widgetChart->graphCount() < ui->spinBoxMaxGraphs->value())
        {
            addChartGraph(label);
            charted.insert(label);
        }
        else if (!hiddenGraphs.contains(label)) // recorded, in case the options change
            hiddenGraphs.insert(label, {QSharedPointer<QCPGraphDataContainer>::create(), -1, hiddenGraphOrder++});
    }

    for (auto j = 0; j < labelList.count(); ++j)
    {
        const auto hidden = hiddenGraphs.constFind(labelList[j]);
        if (hidden != hiddenGraphs.constEnd() && timeStampsList[j] > 0)
            hidden->data->add(QCPGraphData(timeStampsList[j] / 1000.0, numericDataList[j]));
    }
    for (auto hidden = hiddenGraphs.begin(); hidden != hiddenGraphs.end();)
    {
        if (ui->spinBoxMaxTimeRange->value() > 0)
            hidden->data->removeBefore((timeStampsList.last() / 1000.0) - ui->spinBoxMaxTimeRange->value());
        hidden = hidden->data->isEmpty() ? hiddenGraphs.erase(hidden) : std::next(hidden);
    }

    for (auto i = ui->widgetChart->graphCount() - 1; i >= 0; --i) // backwards - graphs may be removed
    {
        QCPGraph *graph = ui->widgetChart->graph(i);

        for (auto j = 0; j < labelList.count(); ++j)
        {
            if (labelList[j] == graph->name()) // If label matches the graphs name - we can start add points to it
            {
                if (timeStampsList[j] > 0) // 0 = no external clock value was parsed yet
                    graph->addData(timeStampsList[j] / 1000.0, numericDataList[j]);

                // no break - slower but if we keep checking for duplicates, we can add multiple points at once
            }
        }

        if (ui->spinBoxMaxTimeRange->value() > 0)
            graph->data()->removeBefore((timeStampsList.last() / 1000.0) - ui->spinBoxMaxTimeRange->value()); // Remove old points

        if (ui->spinBoxRemoveOldLabels->value() > 0)
        {
            int &missing = missingCount[graph->name()];
            missing = labelList.contains(graph->name()) ? 0 : missing + 1;

            if (missing > ui->spinBoxRemoveOldLabels->value())
            {
                missingCount.remove(graph->name());
                if (phaseTracer != nullptr && phaseTracer->graph() == graph)
                    phaseTracer->setGraph(nullptr);
                ui->widgetChart->removeGraph(graph);
            }
        }
    }

    requestChartRefresh();
}

// New data only schedules a redraw; the chart is redrawn at most chartRefreshRate times per second
// instead of after every batch (redrawing was ~75% of the CPU time at 1000 lines/s).
void MainWindow::requestChartRefresh()
{
    if (!chartRefreshTimer.isActive())
        chartRefreshTimer.start();
}

void MainWindow::refreshChart()
{
    if (orientationDirty && orientationView->isVisible())
        refreshOrientationView();

    if (parsedDataDirty)
        refreshParsedDataTable();

    refreshSamplesTable();

    if (!chartPaused) // keep recording while paused, just don't move the view
    {
#ifdef QTSM_HAS_QT_GRAPHS
        if (graphsChartView && graphsChartView->isVisible())
        {
            updateChartRanges(); // QCustomPlot is hidden and not redrawn, but still holds data and ranges
            graphsChartView->sync(ui->widgetChart);
        }
        else
#endif
            ui->widgetChart->replot();
    }
    updateHistoryScrollBar();
}

void MainWindow::setChartRefreshRate(int framesPerSecond)
{
    chartRefreshTimer.setInterval(1000 / qBound(1, framesPerSecond, 240));
}

void MainWindow::on_setSelectedLabels(QList<QString> *labels, bool customRules)
{

    if (!customRules)
    {
        if (labels->count() < 1)
        {
            on_showAllGraphs();
            ui->lineEditCustomParsingRules->clear();
        }
        else
        {
            on_hideAllGraphs();

            if (ui->widgetChart->graphCount() > 0)
            {
                for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
                {
                    if (labels->contains(ui->widgetChart->graph(i)->name()))
                    {
                        ui->widgetChart->legend->item(i)->setSelected(true);
                        on_showSelectedGraph();
                    }
                }
            }
        }
    }
    else
    {
        ui->comboBoxGraphDisplayMode->setCurrentIndex(1);
    }

    ui->lineEditCustomParsingRules->setText(labels->join(" || "));
    emit on_lineEditCustomParsingRules_editingFinished();
}

void MainWindow::clearGraphs(bool replot)
{
    if (phaseTracer != nullptr)
        phaseTracer->setGraph(nullptr); // tracer keeps a raw pointer to its graph

    ui->widgetChart->clearGraphs();
    hiddenGraphs.clear();
    missingCount.clear();
    graphColorIndex = 0;

    if (replot)
        ui->widgetChart->replot();
}

// Space/P pause, X auto-scroll, Y auto-scale, T tracer, L legend. Handled on the chart widget itself:
// unhandled keys bubble up through the parents, and Qt 6.8's QGroupBox swallows Space.
bool MainWindow::handleChartShortcut(int key)
{
    switch (key)
    {
    case Qt::Key_T:
        ui->checkBoxEnableTracer->toggle();
        return true;
    case Qt::Key_X:
        ui->checkBoxAutoTrack->toggle();
        return true;
    case Qt::Key_Y:
        ui->checkBoxAutoRescaleY->toggle();
        return true;
    case Qt::Key_Space:
    case Qt::Key_P:
        pushButtonPauseChart->toggle();
        return true;
    case Qt::Key_L:
        ui->checkBoxShowLegend->toggle();
        return true;
    default:
        return false;
    }
}

void MainWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key::Key_F1)
    {
        QWhatsThis::enterWhatsThisMode();
    }
}


void MainWindow::sendSerial(QString message)
{
    if (ui->comboBoxLineEnding->currentIndex() == 1)
    {
        message = message + "\n";
    }
    else if (ui->comboBoxLineEnding->currentIndex() == 2)
    {
        message = message + "\r";
    }
    else if (ui->comboBoxLineEnding->currentIndex() == 3)
    {
        message = message + "\r\n";
    }

    const bool sent = demo.isOpen() ? demo.send(message.toUtf8()) : serial.send(message);
    if (!sent)
        this->addLog("App >>\t Unable to send! Serial port closed !", true);
}

void MainWindow::saveToRAM(QStringList newlabelList, QList<double> newDataList, QList<long> newTimeList, bool saveText, QString text)
{
    if (ui->checkBoxAutoSaveBuffer->isChecked() == false)
        return;

    if (text.isEmpty() == false && saveText == true)
        parser.appendSetToMemory(newlabelList, newDataList, newTimeList, text);
    else
        parser.appendSetToMemory(newlabelList, newDataList, newTimeList);
}

void MainWindow::loadFromRAM(bool loadText)
{
    QStringList RAMLabels = parser.getLabelStorage();
    QList<double> RAMData = parser.getDataStorage();
    QList<long> RAMTime = parser.getTimeStorage();

    if (loadText)
    {
        QStringList RAMText = parser.getTextList();
        foreach (auto line, RAMText)
            addLog("Mem >>\t" + line);
    }

    if (RAMLabels.isEmpty() || RAMData.isEmpty() || RAMTime.isEmpty())
        return;

    this->processChart(RAMLabels, RAMData, RAMTime);
    this->processTable(RAMLabels, RAMData, RAMTime);
    chartDataModel.invalidate(); // memory may hold data older than what is on the chart
}

void MainWindow::on_checkBoxAutoRefresh_toggled(bool checked)
{
    if (checked == true)
    {
        ui->pushButtonRefresh->setEnabled(false);
        serialDeviceCheckTimer->start(SERIAL_DEVICE_CHECK_TIMER_INTERVAL);
    }
    else
    {
        ui->pushButtonRefresh->setEnabled(true);
        serialDeviceCheckTimer->stop();
    }
}

void MainWindow::on_pushButtonClear_clicked()
{
    ui->textBrowserLogs->clear();
}

void MainWindow::on_lineEditHighlight_returnPressed()
{
    on_highlighLog(ui->lineEditHighlight->text());
}

void MainWindow::on_highlighLog(QString searchString)
{
    QTextDocument *document = ui->textBrowserLogs->document();
    QTextCursor highlightCursor(document);

    // Remove the previous highlights (merging an empty format would change nothing).
    highlightCursor.select(QTextCursor::Document);
    highlightCursor.setCharFormat(QTextCharFormat());
    highlightCursor.setPosition(0, QTextCursor::MoveAnchor);

    if (!searchString.isEmpty())
    {
        QTextCharFormat colorFormat = highlightCursor.charFormat();

        colorFormat.setFontLetterSpacing(110);
        colorFormat.setForeground(ThemeManager::instance().colors().text);
        colorFormat.setFontWeight(QFont::Bold);
        colorFormat.setBackground(ThemeManager::instance().colors().searchHighlight);

        while (!highlightCursor.isNull() && !highlightCursor.atEnd())
        {
            highlightCursor = document->find(searchString, highlightCursor);

            if (!highlightCursor.isNull())
                highlightCursor.mergeCharFormat(colorFormat);
        }
    }
}

void MainWindow::on_checkBoxWrapText_toggled(bool checked)
{
    if (checked)
        ui->textBrowserLogs->setLineWrapMode(QPlainTextEdit::LineWrapMode::WidgetWidth);
    else
        ui->textBrowserLogs->setLineWrapMode(QPlainTextEdit::LineWrapMode::NoWrap);
}

void MainWindow::on_checkBoxEnableTracer_toggled(bool checked)
{
    if (checked)
    {
        createChartTracer();
        connect(ui->widgetChart, SIGNAL(mouseMove(QMouseEvent *)), this, SLOT(on_tracerShowPointValue(QMouseEvent *)));
    }
    else
    {
        disconnect(ui->widgetChart, SIGNAL(mouseMove(QMouseEvent *)), this, SLOT(on_tracerShowPointValue(QMouseEvent *)));
        ui->widgetChart->removeItem(phaseTracer); // plain delete leaves a dangling pointer in QCustomPlot
        phaseTracer = nullptr;
    }

    ui->widgetChart->replot();
}

void MainWindow::createChartTracer()
{
    if (phaseTracer != nullptr)
        ui->widgetChart->removeItem(phaseTracer);

    // add the phase tracer (red circle) which sticks to the graph data:
    this->phaseTracer = new QCPItemTracer(ui->widgetChart);
    this->phaseTracer->setInterpolating(false);

    if (ui->comboBoxTracerStyle->currentText().contains("Crosshair", Qt::CaseSensitivity::CaseInsensitive))
        this->phaseTracer->setStyle(QCPItemTracer::tsCrosshair);
    else
        this->phaseTracer->setStyle(QCPItemTracer::tsCircle);

    this->phaseTracer->setPen(QPen(ThemeManager::instance().colors().warning, 1.5));
    this->phaseTracer->setBrush(ThemeManager::instance().colors().warning);
    this->phaseTracer->setSize(8);
}

void MainWindow::on_pushButtonClearAll_clicked()
{
    ui->widgetChart->xAxis->setRange(-1.0, ui->spinBoxScrollingTimeRange->value());
    ui->widgetChart->yAxis->setRange(-1.0, 1.0);

    parser.restartChartTimer();
    parser.clearExternalClock();

    orientationReceived = false;
    orientationView->setHasData(false);
    clearGraphs(true);

    clearParsedDataTable();

    if (ui->checkBoxClearRAMOnReset->isChecked())
        parser.clearStorage();
}

void MainWindow::on_pushButtonEnablePlot_toggled(bool checked)
{
    ui->pushButtonEnablePlot->setText(checked ? "Resume plotting" : "Stop plotting"); // checked = stopped
}

void MainWindow::on_pushButtonSend_clicked()
{
    sendMessageLineEdit();
}

void MainWindow::on_pushButtonClearHistory_clicked()
{
    commandHistory.clear();
    ui->comboBoxSend->clear();
}

void MainWindow::on_pushButtonClearGraphs_clicked()
{
    clearGraphData(true);
}

// Labels for "Show graphs: Include/Exclude", separated by ||, commas or semicolons.
// Spaces belong to the label ("Graph 0", "Motor speed"), they are not separators (issue #10).
QStringList MainWindow::customGraphLabels() const
{
    static const QRegularExpression separators("\\s*(\\|\\||,|;)\\s*");
    QStringList labels;
    for (const QString &label : ui->lineEditCustomParsingRules->text().split(separators, Qt::SkipEmptyParts))
        if (!label.trimmed().isEmpty())
            labels.append(label.trimmed());
    return labels;
}

void MainWindow::on_lineEditCustomParsingRules_editingFinished()
{
    ui->lineEditCustomParsingRules->setText(customGraphLabels().join(" || "));
    applyGraphOptions();
}

void MainWindow::on_spinBoxMaxGraphs_valueChanged(int arg1)
{
    QPalette paletteRed;
    paletteRed.setColor(QPalette::Text, ThemeManager::instance().colors().warning);

    if (arg1 > 10)
        ui->spinBoxMaxGraphs->setPalette(paletteRed);
    else
        ui->spinBoxMaxGraphs->setPalette(QPalette());

    applyGraphOptions();
}

void MainWindow::on_spinBoxMaxLines_valueChanged(int arg1)
{
    ui->textBrowserLogs->document()->setMaximumBlockCount(arg1);
}

void MainWindow::on_checkBoxAutoTrack_toggled(bool checked)
{
    if (checked)
    {
        ui->spinBoxScrollingTimeRange->setEnabled(true);
        ui->checkBoxAutoRescaleY->setEnabled(true);
    }
    else
    {
        ui->spinBoxScrollingTimeRange->setEnabled(false);
        ui->checkBoxAutoRescaleY->setEnabled(false);
    }
}

void MainWindow::on_spinBoxProcessingDelay_valueChanged(int arg1)
{
    int newInterval = qMax(1, arg1);

    serialPipeline.setBatchInterval(newInterval);
    udpPipeline.setBatchInterval(newInterval);

    QPalette paletteRed;
    paletteRed.setColor(QPalette::Text, ThemeManager::instance().colors().warning);

    if (newInterval > ui->spinBoxProcessingDelay->minimum())
        ui->spinBoxProcessingDelay->setPalette(paletteRed);
    else
        ui->spinBoxProcessingDelay->setPalette(QPalette());
}

void MainWindow::on_comboBoxTracerStyle_currentTextChanged(const QString &)
{
    if (ui->checkBoxEnableTracer->isChecked())
    {
        if (phaseTracer != nullptr)
        {
            disconnect(ui->widgetChart, SIGNAL(mouseMove(QMouseEvent *)), this, SLOT(on_tracerShowPointValue(QMouseEvent *)));
            ui->widgetChart->removeItem(phaseTracer); // plain delete leaves a dangling pointer in QCustomPlot
            phaseTracer = nullptr;
        }

        createChartTracer();
        connect(ui->widgetChart, SIGNAL(mouseMove(QMouseEvent *)), this, SLOT(on_tracerShowPointValue(QMouseEvent *)));

        ui->widgetChart->replot();
    }
}

// Logging that was switched on before connecting starts now. Switched off with a message if the file can't be opened.
void MainWindow::startStandbyLog()
{
    if (!ui->pushButtonLogging->isChecked() || fileLogger.isOpen())
        return;
    if (fileLogger.beginLog(ui->lineEditSaveLogPath->text(), ui->checkBoxAutoLogging->isChecked(), ui->lineEditSaveFileName->text(), ui->checkBoxTruncateFileOnSave->isChecked()))
        return;

    addLog("App >>\t Unable to open the log file in " + ui->lineEditSaveLogPath->text() + " - logging is off!", true);
    if (ui->checkBoxAutoLogging->isChecked())
        ui->checkBoxAutoLogging->setChecked(false); // also switches the button off
    else
        ui->pushButtonLogging->setChecked(false);
}

bool MainWindow::openSerialPort(const QString &portName)
{
    const bool opened = serial.begin(portName, ui->comboBoxBaudRates->currentText().toInt(),
                                     ui->comboBoxDataBits->currentText(), ui->comboBoxParity->currentText(),
                                     ui->comboBoxStopBits->currentText(), ui->comboBoxFlowControl->currentText(),
                                     ui->checkBoxDTR->isChecked());
    if (!opened)
        return false;

    serialPipeline.reset();
    parser.restartChartTimer();

    startStandbyLog();

    connectedPort = PortIdentity::fromInfo(QSerialPortInfo(portName));
    addLog("App >>\t Serial port opened. " + serial.getSerialInfo() + " DTR: " + QString::number(ui->checkBoxDTR->isChecked()), true);
    ui->pushButtonSerialConnect->setText("Disconnect");
    return true;
}

void MainWindow::on_pushButtonSerialConnect_toggled(bool checked)
{
    bool inputError = false;

    if (checked)
    {
        QString parsedPortName = ui->comboBoxDevices->currentData().toString();

        if (parsedPortName.isEmpty())
        {
            addLog("App >>\t No devices available", true);
            addLog("App >>\t Unable to open serial port!", true);
            inputError = true;
        }

        if (ui->comboBoxBaudRates->currentText().toInt() <= 0)
        {
            addLog("App >>\t Invalid baud rate!", true);
            inputError = true;
        }

        if (inputError)
        {
            ui->pushButtonSerialConnect->setChecked(false);
            return;
        }

        if (parsedPortName == demoPortId)
        {
            serialPipeline.reset();
            parser.restartChartTimer();
            demo.start(demoRate);

            startStandbyLog();

            addLog("App >>\t Demo device started (" + QString::number(demo.rate()) + " samples/s). Anything you send is echoed back.", true);
            ui->pushButtonSerialConnect->setText("Disconnect");
            return;
        }

        if (!openSerialPort(parsedPortName))
        {
            ui->pushButtonSerialConnect->setChecked(false);
            addLog("App >>\t Unable to open serial port!", true);
        }
    }
    else
    {
        if (waitingForReconnect)
        {
            stopReconnecting();
            addLog("App >>\t Reconnecting cancelled.", true);
            ui->pushButtonSerialConnect->setText("Connect");
            if (!ui->pushButtonUDPConnect->isChecked())
                fileLogger.closeFile(); // the next device gets its own log
            return;
        }

        serialPipeline.flush(); // show what was already received

        if (demo.isOpen())
        {
            demo.stop();
            addLog("App >>\t Demo device stopped.", true);
            ui->pushButtonSerialConnect->setText("Connect");
            demoListed = false;
            refreshDeviceList();
        }
        else if (serial.end())
        {
            addLog("App >>\t Connection closed.", true);
            ui->pushButtonSerialConnect->setText("Connect");
        }
        else
        {
            ui->pushButtonSerialConnect->setChecked(true);
            addLog("App >>\t Error - unable to close the connection!", true);
        }

        if (!ui->pushButtonSerialConnect->isChecked() && !ui->pushButtonUDPConnect->isChecked())
        {
            fileLogger.closeFile();
        }
    }
}

void MainWindow::on_actionSave_As_triggered()
{
    QString fileName = QFileDialog::getSaveFileName(this, tr("Save Log"), "", tr("(*.txt);;All Files (*)"));

    if (fileName.isEmpty())
    {
        addLog("App >>\t Saving file aborted - filename not specified.", true);
        return;
    }
    else
    {
        QFile file(fileName);
        if (!file.open(QIODevice::WriteOnly))
        {
            QMessageBox::information(this, tr("Unable to open file"), file.errorString());
            return;
        }

        QTextStream out(&file);
        out << ui->textBrowserLogs->toPlainText();
    }
}

void MainWindow::on_actionFull_chart_triggered()
{
    ui->splitterReceivedData->setSizes(QList<int>({0, this->width()}));
}

void MainWindow::on_actionFull_text_view_triggered()
{
    ui->splitterReceivedData->setSizes(QList<int>({this->width(), 0}));
}

void MainWindow::on_action50_50_view_triggered()
{
    ui->splitterReceivedData->setSizes(QList<int>({this->width() / 2, this->width() / 2}));
}

void MainWindow::on_actionWhat_s_new_triggered()
{
    infoDialog.showChangelog();
}

void MainWindow::on_actionQuit_triggered()
{
    this->close();
}

void MainWindow::on_actionPlotter_triggered()
{
    ui->stackedWidgetGraphView->setCurrentIndex(0);
}

void MainWindow::on_action3D_orientation_triggered()
{
    ui->stackedWidgetGraphView->setCurrentWidget(findChild<QWidget *>("pageOrientation"));
}

void MainWindow::on_printPlot(QPrinter *printer)
{
    printer->setPageSize(QPageSize(QPageSize::A4));
    QCPPainter painter(printer);
    QRectF pageRect = printer->pageRect(QPrinter::DevicePixel);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform, true);
    const int plotWidth = qMax(1, chartSize().width()), plotHeight = qMax(1, chartSize().height());
    const double scale = pageRect.width() / plotWidth;

    painter.setMode(QCPPainter::pmNoCaching);
    painter.scale(scale, scale);

    ui->widgetChart->toPainter(&painter, plotWidth, plotHeight);
}

void MainWindow::on_printLog(QPrinter *printer)
{
    ui->textBrowserLogs->print(printer);
}

void MainWindow::on_checkBoxShowLegend_toggled(bool checked)
{
    ui->widgetChart->legend->setVisible(checked);
    ui->widgetChart->replot();
#ifdef QTSM_HAS_QT_GRAPHS
    if (graphsChartView)
        graphsChartView->setLegendVisible(checked);
#endif
}

void MainWindow::on_actionSave_graph_as_triggered()
{
    on_actionImage_triggered();
}

void MainWindow::on_actionPrint_Graph_triggered()
{
    QPrinter chartPrinter;
    chartPrinter.setFullPage(true);

    QPrintPreviewDialog previewDialog(&chartPrinter);
    previewDialog.setWindowFlags(Qt::Window);

    connect(&previewDialog, SIGNAL(paintRequested(QPrinter *)), SLOT(on_printPlot(QPrinter *)));
    previewDialog.exec();
}

void MainWindow::on_actionPrint_log_triggered()
{
    QPrinter logPrinter;

    QPrintPreviewDialog previewLogDialog(&logPrinter);
    previewLogDialog.setWindowFlags(Qt::Window);

    connect(&previewLogDialog, SIGNAL(paintRequested(QPrinter *)), SLOT(on_printLog(QPrinter *)));
    previewLogDialog.exec();
}

void MainWindow::on_pushButtonUDPConnect_toggled(bool checked)
{
    if (checked)
    {
        bool status = false;
        if (ui->comboBoxUDPReceiveMode->currentText().contains("LocalHost"))
        {
            status = networkUDP.begin(QHostAddress::LocalHost, ui->spinBoxUDPReceivePort->value());
        }
        else if (ui->comboBoxUDPReceiveMode->currentText().contains("Any"))
        {
            status = networkUDP.begin(QHostAddress::Any, ui->spinBoxUDPReceivePort->value());
        }
        else if (ui->comboBoxUDPReceiveMode->currentText().contains("SpecialAddress"))
        {
            status = networkUDP.begin(QHostAddress(ui->lineEditUDPTargetIP->text()), ui->spinBoxUDPReceivePort->value());
        }

        if (status == true)
        {
            udpPipeline.reset();
            parser.restartChartTimer();

            startStandbyLog();


            addLog("App >>\t UDP port opened.", true);

            ui->pushButtonUDPConnect->setText("Close Connection");
        }
        else
        {
            addLog("App >>\t UDP error. Unable to bind", true);
            ui->pushButtonUDPConnect->setChecked(false);
        }
    }
    else
    {
        if (networkUDP.end())
        {
            udpPipeline.flush();

            addLog("App >>\t UDP port closed.", true);


            if (!ui->pushButtonSerialConnect->isChecked() && !ui->pushButtonUDPConnect->isChecked())
                fileLogger.closeFile();

            ui->pushButtonUDPConnect->setText("Open Connection");
        }
    }
}

void MainWindow::on_comboBoxUDPSendMode_currentTextChanged(const QString &arg1)
{
    if (arg1.contains("SpecialAddress") || ui->comboBoxUDPReceiveMode->currentText().contains("SpecialAddress"))
        ui->lineEditUDPTargetIP->setEnabled(true);
    else
        ui->lineEditUDPTargetIP->setEnabled(false);
}

void MainWindow::on_comboBoxUDPReceiveMode_currentTextChanged(const QString &arg1)
{
    if (ui->pushButtonUDPConnect->isChecked() == true)
    {
        if (ui->comboBoxUDPReceiveMode->currentText().contains("LocalHost"))
        {
            networkUDP.bind(QHostAddress::LocalHost, ui->spinBoxUDPReceivePort->value());
        }
        else if (ui->comboBoxUDPReceiveMode->currentText().contains("Any"))
        {
            networkUDP.bind(QHostAddress::Any, ui->spinBoxUDPReceivePort->value());
        }
        else if (ui->comboBoxUDPReceiveMode->currentText().contains("SpecialAddress"))
        {
            networkUDP.bind(QHostAddress(ui->lineEditUDPTargetIP->text()), ui->spinBoxUDPReceivePort->value());
        }
    }

    if (arg1.contains("SpecialAddress") || ui->comboBoxUDPSendMode->currentText().contains("SpecialAddress"))
        ui->lineEditUDPTargetIP->setEnabled(true);
    else
        ui->lineEditUDPTargetIP->setEnabled(false);
}

void MainWindow::on_pushButtonLogging_toggled(bool checked)
{
    if (checked)
    {
        if (ui->checkBoxAutoLogging->isChecked() == false && ui->lineEditSaveFileName->text().isEmpty())
        {
            addLog("App >>\t logger error - filename not specified !", true);
            ui->pushButtonLogging->setChecked(false);
            return;
        }

        if (ui->pushButtonSerialConnect->isChecked() || ui->pushButtonUDPConnect->isChecked())
        {
            if (!fileLogger.beginLog(ui->lineEditSaveLogPath->text(), ui->checkBoxAutoLogging->isChecked(), ui->lineEditSaveFileName->text(), ui->checkBoxTruncateFileOnSave->isChecked()))
            {
                addLog("App >>\t logger error - unable to open File", true);
                ui->pushButtonLogging->setChecked(false);
                return;
            }
        }

        ui->comboBoxLogFormat->setEnabled(false);
        ui->pushButtonLogging->setText("Disable Logging");
    }
    else
    {
        ui->comboBoxLogFormat->setEnabled(true);
        ui->pushButtonLogging->setText("Enable Logging");
        fileLogger.closeFile();
    }
}

void MainWindow::on_checkBoxAutoLogging_toggled(bool checked)
{
    if (checked)
    {
        ui->pushButtonLogging->setEnabled(false);
        ui->lineEditSaveFileName->setEnabled(false);
        ui->pushButtonAddDateTime->setEnabled(false);
        ui->comboBoxLogFormat->setEnabled(false);

        if (!ui->lineEditSaveFileName->text().startsWith(autoLogFileName))
            manualLogFileName = ui->lineEditSaveFileName->text(); // given back when auto-logging is turned off
        ui->lineEditSaveFileName->setText(withLogExtension(autoLogFileName));

        ui->pushButtonLogging->setChecked(true); // Trigger begin log
        if (!ui->pushButtonLogging->isChecked()) // the file could not be opened
        {
            ui->checkBoxAutoLogging->setChecked(false);
            return;
        }
        ui->pushButtonLogging->setText("Auto");
    }
    else
    {
        ui->pushButtonLogging->setEnabled(true);
        ui->lineEditSaveFileName->setEnabled(true);
        ui->pushButtonAddDateTime->setEnabled(true);

        ui->pushButtonLogging->setChecked(false);
        ui->pushButtonLogging->setText("Enable Logging");

        ui->lineEditSaveFileName->setText(withLogExtension(manualLogFileName.isEmpty() ? "Log" : manualLogFileName));
        ui->comboBoxLogFormat->setEnabled(true);
    }
}

QString MainWindow::defaultLogPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/QtSerialMonitor/Logs";
}

void MainWindow::on_pushButtonSetDefaultLogPath_clicked()
{
    ui->lineEditSaveLogPath->setText(defaultLogPath());
}

void MainWindow::on_pushButtonAddDateTime_clicked()
{
    ui->lineEditSaveFileName->setText(QDateTime::currentDateTime().toString("yyyy-MM-dd_hh.mm.ss.zzz_") + ui->lineEditSaveFileName->text()); // no ':' - invalid in Windows file names
}

void MainWindow::on_pushButtonLogPath_clicked()
{
    QString newPath;
    if (QDir(ui->lineEditSaveLogPath->text()).isReadable())
        newPath = QFileDialog::getExistingDirectory(this, "Set log path:", ui->lineEditSaveLogPath->text());
    else
        newPath = QFileDialog::getExistingDirectory(this, "Set log path:", QDir::homePath());

    if (newPath.isEmpty() == false)
        ui->lineEditSaveLogPath->setText(newPath);
}

// In the canReadLine modes unfinished text is shown soon, but a device may pause in the middle of a line
// (print a label, then wait for the sensor) - give it time before the line is parsed as it is.
void MainWindow::updatePartialLineTimeout()
{
    const bool waitsForLines = ui->comboBoxSerialReadMode->currentIndex() <= canReadLine_ReadAll;
    serialPipeline.setPartialLineTimeout(waitsForLines ? 2000 : 100);
}

void MainWindow::on_comboBoxSerialReadMode_currentIndexChanged(int index)
{
    serial.setReadMode(index);
    updatePartialLineTimeout();
}

void MainWindow::on_actionAbout_Qt_triggered()
{
    qApp->aboutQt();
}

void MainWindow::on_pushButtonClearTable_clicked()
{
    clearParsedDataTable();
}

void MainWindow::on_tableWidgetParsedData_customContextMenuRequested(const QPoint &pos)
{
    QMenu *menu = new QMenu(this);
    menu->setAttribute(Qt::WidgetAttribute::WA_DeleteOnClose);

    menu->addAction("Apply to custom display", this, [this]()
                    { emit on_pushButtonSetSelectedToGraph_clicked(); }); // C++ lambda expression

    menu->addAction("Copy as text", this, [this]()
                    {
                        QString copyText;
                        foreach (auto item, ui->tableWidgetParsedData->selectedItems())
                            copyText.append(item->text() + " ");
                        QApplication::clipboard()->setText(copyText);
                    }); // C++ lambda expression

    menu->addAction("Set as clock label", this, [this]()
                    {
                        const auto selected = ui->tableWidgetParsedData->selectedItems();
                        if (!selected.isEmpty())
                            ui->lineEditExternalClockLabel->setText(selected.first()->text());
                    });

    menu->addAction("Reset statistics", this, &MainWindow::resetChannelStatistics);

    menu->addAction("Clear table contents", this, [this]()
                    { clearParsedDataTable(); });

    menu->popup(ui->tableWidgetParsedData->mapToGlobal(pos));
}

void MainWindow::on_pushButtonSetSelectedToGraph_clicked()
{
    QStringList tableLabels;
    for (auto i = 0; i < ui->tableWidgetParsedData->rowCount(); ++i)
    {
        if (ui->tableWidgetParsedData->item(i, 0)->isSelected())
            tableLabels.append(ui->tableWidgetParsedData->item(i, 0)->text());
    }


    if (ui->spinBoxMaxGraphs->value() < tableLabels.count())
        ui->spinBoxMaxGraphs->setValue(tableLabels.count());

    on_setSelectedLabels(&tableLabels);
}

void MainWindow::on_toolButtonAdvancedGraphMenu_clicked()
{
    if (ui->toolButtonAdvancedGraphMenu->arrowType() == Qt::ArrowType::DownArrow)
    {
        ui->splitterGraphTable->setSizes({ui->groupBoxLog->height(), 0});
        ui->toolButtonAdvancedGraphMenu->setArrowType(Qt::ArrowType::UpArrow);
    }
    else
    {
        ui->splitterGraphTable->setSizes({static_cast<int>(ui->groupBoxLog->height() * 0.75), static_cast<int>(ui->groupBoxLog->height() * 0.25)});
        ui->toolButtonAdvancedGraphMenu->setArrowType(Qt::ArrowType::DownArrow);
    }
}

void MainWindow::on_splitterGraphTable_splitterMoved(int pos, int /*index*/)
{
    if (pos < ui->splitterGraphTable->height() - 30)
        ui->toolButtonAdvancedGraphMenu->setArrowType(Qt::ArrowType::DownArrow);
    else
        ui->toolButtonAdvancedGraphMenu->setArrowType(Qt::ArrowType::UpArrow);
}

void MainWindow::on_pushButtonTextLogToggle_toggled(bool checked)
{
    if (checked)
    {
        ui->pushButtonTextLogToggle->setText("Resume text");
    }
    else
    {
        ui->pushButtonTextLogToggle->setText("Pause text");
    }
}

void MainWindow::on_lineEditExternalClockLabel_editingFinished()
{
    ui->lineEditExternalClockLabel->setText(ui->lineEditExternalClockLabel->text().simplified());
}

void MainWindow::on_actionImport_triggered()
{
    if (fileReader.isBusy())
        return; // the progress dialog has the Cancel button

    QSettings settings = appSettings();
    const QString lastFile = settings.value("data/lastImportFile", ui->lineEditSaveLogPath->text()).toString();
    const QString path = QFileDialog::getOpenFileName(this, "Import data", lastFile, "Logs (*.csv *.txt);;CSV files (*.csv);;Text files (*.txt);;All files (*)");
    if (path.isEmpty())
        return;
    settings.setValue("data/lastImportFile", path);
    importFile(path);
}

// Loads a CSV or text log (by extension) on a worker thread, replacing the chart data.
bool MainWindow::importFile(const QString &path)
{
    const QFileInfo fileInfo(path);
    if (fileReader.isBusy() || !fileInfo.isFile() || !fileInfo.isReadable())
    {
        addLog("App >>\t Error - unable to import " + path, true);
        return false;
    }

    FileReader::Options options;
    options.csv = fileInfo.suffix().compare("csv", Qt::CaseInsensitive) == 0;
    options.useExternalClockLabel = ui->comboBoxClockSource->currentIndex() == 1;
    options.clockLabel = ui->lineEditExternalClockLabel->text();

    if (!fileReader.load(path, options))
        return false;

    // Shown only if loading takes a moment; Cancel stops the worker (handleFileLoaded closes it).
    auto *progress = new QProgressDialog("Importing " + fileInfo.fileName() + "...", "Cancel", 0, 100, this);
    progress->setObjectName("importProgress");
    progress->setWindowTitle("Import");
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(400);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    progress->setAttribute(Qt::WA_DeleteOnClose);
    connect(&fileReader, &FileReader::progress, progress, &QProgressDialog::setValue);
    connect(&fileReader, &FileReader::loaded, progress, &QProgressDialog::close);
    connect(progress, &QProgressDialog::canceled, &fileReader, &FileReader::cancel);
    importFileName = fileInfo.fileName();
    return true;
}

void MainWindow::handleFileLoaded(const FileReader::Result &result)
{
    if (!result.error.isEmpty())
    {
        addLog("App >>\t Error - unable to read file: " + result.error, true);
        return;
    }

    if (result.cancelled)
    {
        addLog("App >>\t Import cancelled.", true);
        return;
    }

    if (result.values.isEmpty())
    {
        addLog("App >>\t No values found in " + importFileName + ".", true);
        return;
    }

    clearGraphs(true); // only now - a cancelled or failed import keeps the chart
    parser.clearStorage();
    chartDataModel.invalidate();
    this->processChart(result.labels, result.values, result.timeStamps);
    this->processTable(result.labels, result.values, result.timeStamps);
    this->saveToRAM(result.labels, result.values, result.timeStamps);

    addLog("App >>\t Imported " + QString::number(result.values.count()) + " values from " + importFileName + ".", true);
}

void MainWindow::on_pushButtonLoadRAMBuffer_clicked()
{
    if (ui->checkBoxRAMClearChart->isChecked())
        this->clearGraphData(false);

    loadFromRAM((bool)ui->comboBoxRAMLoadMode->currentIndex());
}

void MainWindow::on_pushButtonRAMClear_clicked()
{
    parser.clearStorage();
}

// "Save" on the Parser memory tab (enabled when automatic saving is off): stores the plotted data.
void MainWindow::on_pushButtonSaveParserMemory_clicked()
{
    QStringList labels;
    QList<double> values;
    QList<long> timeStamps;

    for (auto i = 0; i < ui->widgetChart->graphCount(); ++i)
    {
        const QCPGraph *graph = ui->widgetChart->graph(i);
        for (auto it = graph->data()->constBegin(); it != graph->data()->constEnd(); ++it)
        {
            labels.append(graph->name()); // one label per value - the lists are parallel
            values.append(it->value);
            timeStamps.append(qRound64(it->key * 1000.0)); // chart keys are seconds, storage is milliseconds
        }
    }

    const QString text = ui->comboBoxRAMSaveMode->currentIndex() == 1 ? ui->textBrowserLogs->toPlainText() : QString();
    parser.appendSetToMemory(labels, values, timeStamps, text);
    addLog("App >>\t Saved " + QString::number(values.count()) + " values to parser memory.", true);
}

void MainWindow::on_actionInfo_triggered()
{
    infoDialog.show();
}

void MainWindow::on_comboBoxLoggingMode_currentIndexChanged(int index)
{
    if (index == 0)
        ui->checkBoxSimplifyLog->setEnabled(true);
    else if (index == 1)
        ui->checkBoxSimplifyLog->setEnabled(false);
}

void MainWindow::on_actionWhats_this_triggered()
{
    QWhatsThis::enterWhatsThisMode();
}

// "name", "name.txt" or "name.csv" -> name with the extension of the selected log format.
QString MainWindow::withLogExtension(QString fileName) const
{
    fileName = fileName.trimmed();
    if (fileName.isEmpty())
        return fileName;
    if (fileName.endsWith(".txt", Qt::CaseInsensitive) || fileName.endsWith(".csv", Qt::CaseInsensitive))
        fileName.chop(4);
    return fileName + ui->comboBoxLogFormat->currentText();
}

void MainWindow::on_lineEditSaveFileName_editingFinished()
{
    ui->lineEditSaveFileName->setText(withLogExtension(ui->lineEditSaveFileName->text()));
}

void MainWindow::on_checkBoxAutoSaveBuffer_toggled(bool checked)
{
    parser.clearStorage();
    ui->pushButtonSaveParserMemory->setEnabled(!checked);
}

void MainWindow::on_comboBoxClockSource_currentIndexChanged(int index)
{
    if (index == 1)
    {
        ui->lineEditExternalClockLabel->setEnabled(true);
        ui->comboBoxExternalTimeFormat->setEnabled(true);
    }
    else
    {
        ui->lineEditExternalClockLabel->setEnabled(false);
        ui->comboBoxExternalTimeFormat->setEnabled(false);
    }
}

void MainWindow::on_comboBoxFormat_currentIndexChanged(int index)
{
    if (index == 0)
        ui->comboBoxTextProcessing->setEnabled(true);
    else
        ui->comboBoxTextProcessing->setEnabled(false);
}

void MainWindow::on_toolButtonHideTable_clicked()
{
    ui->splitterGraphTable->setSizes({ui->splitterGraphTable->width(), 0});
    ui->toolButtonAdvancedGraphMenu->setArrowType(Qt::ArrowType::UpArrow);
}

void MainWindow::on_actionHide_parser_data_triggered()
{
    ui->splitterGraphTable->setSizes({ui->splitterGraphTable->width(), 0});
}

void MainWindow::on_actionShow_parser_data_triggered()
{
    ui->splitterGraphTable->setSizes({ui->splitterGraphTable->width(), ui->splitterGraphTable->height() / 2});
}

void MainWindow::on_comboBoxLogFormat_currentIndexChanged(int index)
{
    ui->comboBoxLoggingMode->setEnabled((bool)index);
    ui->checkBoxSimplifyLog->setEnabled((bool)index);

    ui->lineEditSaveFileName->setText(withLogExtension(ui->lineEditSaveFileName->text())); // only the extension, not "csv" inside the name
}

void MainWindow::on_comboBoxGraphDisplayMode_currentIndexChanged(int index)
{
    applyGraphOptions();

    QPalette paletteRed;
    paletteRed.setColor(QPalette::Text, ThemeManager::instance().colors().warning);

    if (index == 0)
    {
        ui->lineEditCustomParsingRules->setEnabled(false);
        ui->labelParsingRules->setEnabled(false);
        ui->comboBoxGraphDisplayMode->setPalette(QPalette()); // Empty = default (OS specific !)
    }
    else
    {
        ui->lineEditCustomParsingRules->setEnabled(true);
        ui->labelParsingRules->setEnabled(true);
        ui->comboBoxGraphDisplayMode->setPalette(paletteRed);
    }
}


// https://stackoverflow.com/questions/27353026/qtableview-output-save-as-csv-or-txt
void MainWindow::exportTableLogToCSV(QTableView *table, QChar sep)
{
    const QString fileName = QFileDialog::getSaveFileName(this, "Save file", QDir::homePath() + "/log_table.csv", "CSV files (*.csv);;All files (*.*)");
    if (fileName.isEmpty())
        return;

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const bool saved = CsvExport::writeTable(fileName, table->model(), sep, &error);
    QApplication::restoreOverrideCursor();

    addLog(saved ? "App >>\t Exported " + QString::number(table->model()->rowCount()) + " rows to " + fileName
                 : "App >>\t Error - unable to export: " + error,
           true);
}

void MainWindow::exportArraysToCSV(QStringList labelList, QList<QList<double>> dataColums, QChar sep)
{
    const QString fileName = QFileDialog::getSaveFileName(this, "Save file", QDir::homePath() + "/data.csv", "CSV files (*.csv);;All files (*.*)");
    if (fileName.isEmpty())
        return;

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const bool saved = CsvExport::writeColumns(fileName, labelList, dataColums, sep, &error);
    QApplication::restoreOverrideCursor();

    addLog(saved ? "App >>\t Exported " + QString::number(dataColums.isEmpty() ? 0 : dataColums.first().count()) + " rows to " + fileName
                 : "App >>\t Error - unable to export: " + error,
           true);
}

void MainWindow::on_pushButtonExportLogTableToCSV_clicked()
{
    this->exportTableLogToCSV(ui->tableWidgetLogTable);
}

void MainWindow::on_pushButtonSerialLogScrollown_clicked()
{
    ui->textBrowserLogs->verticalScrollBar()->setValue(ui->textBrowserLogs->verticalScrollBar()->maximum());
}

void MainWindow::on_actionFull_parser_data_triggered()
{
    ui->splitterGraphTable->setSizes({0, ui->splitterGraphTable->height()});
}

void MainWindow::on_actionImage_triggered()
{
    QString filename = QFileDialog::getSaveFileName(this, tr("Save File"), QDir::homePath() + "/export.png",
                                                    tr("PNG image (*.png);;JPEG image (*.jpg *.jpeg);;BMP image (*.bmp);;PDF vector (*.pdf)"));
    if (filename.isEmpty())
        return;

    saveChartImage(filename);
}

QSize MainWindow::chartSize() const
{
    // With Qt Graphs the QCustomPlot widget is hidden and its own size may never have been set.
#ifdef QTSM_HAS_QT_GRAPHS
    if (graphsChartView && graphsChartView->isVisible())
        return graphsChartView->size();
#endif
    return ui->widgetChart->size();
}

bool MainWindow::saveChartImage(QString filename)
{
    const QString suffix = QFileInfo(filename).suffix().toLower();
    const QSize size = chartSize();
    bool saved = false;

    if (suffix == "jpg" || suffix == "jpeg")
        saved = ui->widgetChart->saveJpg(filename, size.width(), size.height());
    else if (suffix == "bmp")
        saved = ui->widgetChart->saveBmp(filename, size.width(), size.height());
    else if (suffix == "pdf")
        saved = ui->widgetChart->savePdf(filename, size.width(), size.height());
    else
    {
        if (suffix != "png")
            filename += ".png";
        saved = ui->widgetChart->savePng(filename, size.width(), size.height());
    }

    addLog(saved ? "App >>\t Graph saved to " + filename : "App >>\t Error - unable to save graph to " + filename, true);
    return saved;
}

void MainWindow::on_actionto_csv_triggered()
{
    QStringList columnNames;
    QList<QList<double>> columnsData;

    parser.getCSVReadyData(&columnNames, &columnsData);

    this->exportArraysToCSV(columnNames, columnsData, ',');
}
