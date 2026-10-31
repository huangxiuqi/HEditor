/**
 * 文档纵坐标到"哪一页、页内多少磅"的换算。
 *
 * 这里是唯一实现：命中、图片落点、图片拖动、表格定位的坐标折算都走它。宿主把页摆在
 * pagePxHeight + pageGapPx 这些整数像素上，所以页号必须按像素步距折 —— 按未取整的磅
 * 步距折，误差随页号累积：2000 段文档第 160 页上偏下约 130 px（0.6 磅/页乘 160 页），
 * 表象是"最后几页点哪都偏下"。
 */
#pragma once

namespace heditor {

/**
 * 折算需要的三个数。
 */
struct PageGeometry {
    /**
     * 设备像素密度（缩放倍数乘 4/3，再乘 DPR）。
     */
    float density = 1.0f;

    /**
     * 一页位图的高度（设备像素）。
     */
    int page_px_h = 0;

    /**
     * 页间隙（设备像素）。
     */
    int gap_px = 0;
};

/**
 * 一次折算的结果。
 */
struct PageRef {
    /**
     * 页号（从 0 起，负坐标夹到第 0 页）。
     */
    int page = 0;

    /**
     * 页内纵坐标（磅）。
     */
    float local_pt = 0.0f;

    /**
     * 页内纵坐标（设备像素，未夹取）。要按版心夹取时用它。
     */
    float local_px = 0.0f;

    /**
     * 是否落在页内（含上下边界）。
     */
    bool in_page = true;

    /**
     * 几何是否合法并真的折算了。
     *
     * 为假时 page / local_pt 原样返回输入，local_px 不可用（密度可能为 0，不能拿它除）。
     */
    bool scaled = false;
};

/**
 * 把文档纵坐标折成页号与页内坐标。
 *
 * @param y_pt_doc 文档纵坐标（磅）
 * @param g 页几何
 * @return 页号、页内磅、页内像素、是否落在页内、是否折算过
 */
PageRef pageRefAt(float y_pt_doc, const PageGeometry& g);

}  // namespace heditor
