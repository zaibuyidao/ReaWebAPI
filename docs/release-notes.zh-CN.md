# ReaWebAPI

## 版本更新

- `LICE_FillConvexPolygon` 直接将坐标、增益和模式传给 REAPER SDK，由宿主处理选边、裁剪和混合。
- `LICE_ScaledBlit` 放开符合原生运算及存储范围的宽步幅反向采样、源 Alpha 高增益和模式标志位。
- `LICE_ThickFLine` 由 SDK 处理混合模式，并开放经验证的极远斜线、整数边界端点、高增益和超宽笔画。大型不透明及半透明粗线按裁剪后的可见像素和抗锯齿区段计量，支持部分覆盖的轴向笔画和浅斜线。
