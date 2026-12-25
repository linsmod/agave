/*!
 * domain.js · L2 能力：取值范围（静态或动态）
 * ------------------------------------------------------------------
 * 为什么单独成层：NumberBox / Slider / ColorPicker / PropertyGrid 都要回答
 * "这个值能取到哪、步进多少、有哪些选项"，而这三个问题在声明里可能是函数
 * （跟着数据走，比如"最大长度 = 当前样本点数"）。求值失败不能炸控件。
 *
 * 两条硬规矩：
 * · fn 抛错 → ok:false，调用方降级（按无界处理），绝不把异常抛给 UI。
 * · 动态边界只标记 dynamic，不在提交时硬钳位 —— 边界可能比用户输入还晚到。
 */

import { isNum } from '../util.js';

function evalField(raw, ctx) {
  if (typeof raw === 'function') {
    try {
      return { value: raw(ctx), dynamic: true, ok: true, error: null };
    } catch (error) {
      return { value: null, dynamic: true, ok: false, error };
    }
  }
  return { value: raw, dynamic: false, ok: true, error: null };
}

/**
 * @param {object} spec 归一或未归一的参数声明（读 min/max/step/options）
 * @param {*} ctx 传给 fn 边界的上下文
 * @returns {{min:number|null,max:number|null,step:number|null,options:Array|null,
 *            ok:boolean,dynamic:boolean,error:Error|null}}
 */
export function resolveDomain(spec, ctx) {
  const s = (spec && typeof spec === 'object') ? spec : {};
  const out = {
    min: null, max: null, step: null, options: null,
    ok: true, dynamic: false, error: null,
  };

  for (const key of ['min', 'max', 'step']) {
    const r = evalField(s[key], ctx);
    if (r.dynamic) out.dynamic = true;
    if (!r.ok) {
      out.ok = false;
      out.error = out.error || r.error;
    }
    out[key] = isNum(r.value) ? r.value : null;
  }

  const ro = evalField(s.options, ctx);
  if (ro.dynamic) out.dynamic = true;
  if (!ro.ok) {
    out.ok = false;
    out.error = out.error || ro.error;
  }
  if (Array.isArray(ro.value)) out.options = ro.value.slice();
  else if (ro.value != null && ro.ok) out.options = null;

  if (out.step != null && !(out.step > 0)) out.step = null;
  // 上下界写反是声明错误，不是数据错误：交换比抛错更有利于继续渲染
  if (out.min != null && out.max != null && out.min > out.max) {
    const t = out.min;
    out.min = out.max;
    out.max = t;
  }
  return out;
}

/** 值是否落在（静态）范围内；动态边界不参与判断 */
export function inDomain(value, domain) {
  if (!isNum(value)) return false;
  if (!domain) return true;
  if (isNum(domain.min) && value < domain.min) return false;
  if (isNum(domain.max) && value > domain.max) return false;
  return true;
}

/** 是否有一侧是运行期才定的边界 */
export function isDynamic(domain) {
  return !!(domain && domain.dynamic);
}
