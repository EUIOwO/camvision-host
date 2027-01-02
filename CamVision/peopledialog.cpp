#include "peopledialog.h"
#include "ui_peopledialog.h"

#include <QHeaderView>

PeopleDialog::PeopleDialog(QWidget *parent) : QDialog(parent), ui(new Ui::PeopleDialog)
{
    ui->setupUi(this);

    // 空壳：只接关闭；人员库 / 样本录入逻辑在 W10-7 / W10-8 补
    connect(ui->btnDialogClose, &QPushButton::clicked, this, &QDialog::reject);
    connect(ui->btnCancelPeople, &QPushButton::clicked, this, &QDialog::reject);

    ui->btnAddPerson->setEnabled(false);
    ui->btnDeletePerson->setEnabled(false);
    ui->btnSavePerson->setEnabled(false);
    ui->btnChoosePhoto->setEnabled(false);
    ui->btnCaptureSample->setEnabled(false);
    ui->tablePeople->horizontalHeader()->setStretchLastSection(true);
    ui->tablePeople->verticalHeader()->setVisible(false);
}

PeopleDialog::~PeopleDialog()
{
    delete ui;
}
