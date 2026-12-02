#pragma once

#include <QLayout>
#include <QList>

namespace MacishType::Fcitx5 {

// Places items left to right at their size hints, wrapping to a new line
// when the next one would overflow the width. An item is never split, so a
// code and its annotation, laid out as one widget, stay together.
class FlowLayout : public QLayout {
public:
    FlowLayout(int horizontalSpacing, int verticalSpacing,
               QWidget *parent = nullptr);
    ~FlowLayout() override;

    void addItem(QLayoutItem *item) override;
    int count() const override;
    QLayoutItem *itemAt(int index) const override;
    QLayoutItem *takeAt(int index) override;
    Qt::Orientations expandingDirections() const override;
    bool hasHeightForWidth() const override;
    int heightForWidth(int width) const override;
    QSize minimumSize() const override;
    QSize sizeHint() const override;
    void setGeometry(const QRect &rect) override;

private:
    // Lays the items out in `rect`, moving them only when `apply` is set;
    // returns the height used.
    int arrange(const QRect &rect, bool apply) const;

    QList<QLayoutItem *> items_;
    int horizontalSpacing_;
    int verticalSpacing_;
};

} // namespace MacishType::Fcitx5
