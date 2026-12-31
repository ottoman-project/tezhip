; Assemble with DXC 1.9 (IDxcAssembler::AssembleToContainer).
; Each thread reads the first two of twelve input words and writes the high and
; low halves of the unsigned product, then of the signed product. See bits.c.
target datalayout = "e-m:e-p:32:32-i1:32-i8:32-i16:32-i32:32-i64:64-f16:32-f32:32-f64:64-n8:16:32:64"
target triple = "dxil-ms-dx"
%dx.types.Handle = type { i8* }
%dx.types.ResRet.i32 = type { i32, i32, i32, i32, i32 }
%"class.StructuredBuffer<unsigned int>" = type { i32 }
%"class.RWStructuredBuffer<unsigned int>" = type { i32 }
%dx.types.twoi32 = type { i32, i32 }
declare %dx.types.twoi32 @dx.op.binaryWithTwoOuts.i32(i32, i32, i32) nounwind readnone

define void @main() {
  %1 = call %dx.types.Handle @dx.op.createHandle(i32 57, i8 1, i32 0, i32 0, i1 false)
  %2 = call %dx.types.Handle @dx.op.createHandle(i32 57, i8 0, i32 0, i32 0, i1 false)
  %3 = call i32 @dx.op.threadId.i32(i32 93, i32 0)
  %4 = mul i32 %3, 12
  %5 = call %dx.types.ResRet.i32 @dx.op.bufferLoad.i32(i32 68, %dx.types.Handle %2, i32 %4, i32 0)
  %6 = extractvalue %dx.types.ResRet.i32 %5, 0
  %7 = or i32 %4, 1
  %8 = call %dx.types.ResRet.i32 @dx.op.bufferLoad.i32(i32 68, %dx.types.Handle %2, i32 %7, i32 0)
  %9 = extractvalue %dx.types.ResRet.i32 %8, 0
  %unsigned = call %dx.types.twoi32 @dx.op.binaryWithTwoOuts.i32(i32 42, i32 %6, i32 %9)
  %uhi = extractvalue %dx.types.twoi32 %unsigned, 0
  %ulo = extractvalue %dx.types.twoi32 %unsigned, 1
  %signed = call %dx.types.twoi32 @dx.op.binaryWithTwoOuts.i32(i32 41, i32 %6, i32 %9)
  %shi = extractvalue %dx.types.twoi32 %signed, 0
  %slo = extractvalue %dx.types.twoi32 %signed, 1
  %10 = shl i32 %3, 2
  call void @dx.op.bufferStore.i32(i32 69, %dx.types.Handle %1, i32 %10, i32 0, i32 %uhi, i32 undef, i32 undef, i32 undef, i8 1)
  %11 = or i32 %10, 1
  call void @dx.op.bufferStore.i32(i32 69, %dx.types.Handle %1, i32 %11, i32 0, i32 %ulo, i32 undef, i32 undef, i32 undef, i8 1)
  %12 = or i32 %10, 2
  call void @dx.op.bufferStore.i32(i32 69, %dx.types.Handle %1, i32 %12, i32 0, i32 %shi, i32 undef, i32 undef, i32 undef, i8 1)
  %13 = or i32 %10, 3
  call void @dx.op.bufferStore.i32(i32 69, %dx.types.Handle %1, i32 %13, i32 0, i32 %slo, i32 undef, i32 undef, i32 undef, i8 1)
  ret void
}
declare i32 @dx.op.threadId.i32(i32, i32) #0
declare %dx.types.Handle @dx.op.createHandle(i32, i8, i32, i32, i1) #1
declare void @dx.op.bufferStore.i32(i32, %dx.types.Handle, i32, i32, i32, i32, i32, i32, i8) #2
declare %dx.types.ResRet.i32 @dx.op.bufferLoad.i32(i32, %dx.types.Handle, i32, i32) #1
attributes #0 = { nounwind readnone }
attributes #1 = { nounwind readonly }
attributes #2 = { nounwind }
!llvm.ident = !{!0}
!dx.version = !{!1}
!dx.valver = !{!2}
!dx.shaderModel = !{!3}
!dx.resources = !{!4}
!dx.entryPoints = !{!10}
!0 = !{!"dxc(private) 1.8.0.4950 (b106a961d)"}
!1 = !{i32 1, i32 0}
!2 = !{i32 1, i32 9}
!3 = !{!"cs", i32 6, i32 0}
!4 = !{!5, !8, null, null}
!5 = !{!6}
!6 = !{i32 0, %"class.StructuredBuffer<unsigned int>"* undef, !"", i32 0, i32 0, i32 1, i32 12, i32 0, !7}
!7 = !{i32 1, i32 4}
!8 = !{!9}
!9 = !{i32 0, %"class.RWStructuredBuffer<unsigned int>"* undef, !"", i32 0, i32 0, i32 1, i32 12, i1 false, i1 false, i1 false, !7}
!10 = !{void ()* @main, !"main", null, !4, !11}
!11 = !{i32 0, i64 16, i32 4, !12}
!12 = !{i32 64, i32 1, i32 1}
