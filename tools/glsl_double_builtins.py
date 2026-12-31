"""Writes src/rumi/glsl/glsl_double_builtins.yugo: GLSL 4.00's double arithmetic and functions as GLSL over pairs of
uints. Metal has no doubles, so Rumi lowers a double to a uvec2 of its low and high words and its
operators to calls of the `gl_d_*` functions here; the functions over doubles are GLSL of those operators.

    python3 -B tools/glsl_double_builtins.py            writes the table
    python3 -B tools/glsl_double_builtins.py --check    fails if the table is out of date
    python3 -B tools/glsl_double_builtins.py --test     checks the arithmetic against the CPU's doubles (needs clang++)

The arithmetic is IEEE 754's binary64, rounded to nearest even, denormals kept. A significand under work is two uints
with its leading bit at bit 62 and ten bits below the double's last, bit 0 collecting what was shifted out.
"""
import pathlib
import re
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parent.parent
output = root / "src/rumi/glsl/glsl_double_builtins.yugo"

NAN = "uvec2(0u,0x7ff80000u)"

# The arithmetic, in order of use: (its constant in Yugo, or "" for a helper; the function).
PRIMITIVES = [
    ("", "uvec2 gl_d_shl(uvec2 m,int n){if(n==0)return m;if(n>=32)return uvec2(0u,m.x<<uint(n-32));"
         "return uvec2(m.x<<uint(n),(m.y<<uint(n))|(m.x>>uint(32-n)));}"),
    # Right, the bits shifted out gathered in bit 0.
    ("", "uvec2 gl_d_shr(uvec2 m,int n){if(n==0)return m;if(n>=64)return uvec2(uint((m.x|m.y)!=0u),0u);"
         "if(n==32)return uvec2(m.y|uint(m.x!=0u),0u);"
         "if(n>32)return uvec2((m.y>>uint(n-32))|uint((m.x|(m.y<<uint(64-n)))!=0u),0u);"
         "return uvec2((m.x>>uint(n))|(m.y<<uint(32-n))|uint((m.x<<uint(32-n))!=0u),m.y>>uint(n));}"),
    ("", "int gl_d_msb(uvec2 m){return m.y!=0u?32+findMSB(m.y):findMSB(m.x);}"),
    ("", "bool gl_d_nan(uvec2 a){return (a.y&0x7fffffffu)+uint(a.x!=0u)>0x7ff00000u;}"),
    ("", "bool gl_d_zero(uvec2 a){return ((a.y&0x7fffffffu)|a.x)==0u;}"),
    # The double of sign `s` whose significand `m` has its leading bit at 62, of biased exponent `e`: rounded, a denormal or
    # an infinity where the exponent says.
    ("", "uvec2 gl_d_pack(uint s,int e,uvec2 m){if(e>=2047)return uvec2(0u,s|0x7ff00000u);"
         "if(e<1){m=gl_d_shr(m,1-e);e=1;}uint r=m.x&0x3ffu;uint l=m.x+0x200u;uint h=m.y+uint(l<m.x);"
         "l=(l>>10u)|(h<<22u);if(r==0x200u)l&=0xfffffffeu;return uvec2(l,s|((uint(e-1)<<20u)+(h>>10u)));}"),
    # ... whose significand has its leading bit anywhere (it has one), `e` being bit 62's exponent.
    ("", "uvec2 gl_d_norm(uint s,int e,uvec2 m){int n=62-gl_d_msb(m);if(n>=0)m=gl_d_shl(m,n);else m=gl_d_shr(m,1);"
         "return gl_d_pack(s,e-n,m);}"),
    # A finite double's significand, its leading bit at 62, and biased exponent (a denormal's below 1).
    ("", "uvec2 gl_d_open(uvec2 a,out int e){e=int(a.y>>20u)&2047;uvec2 m=uvec2(a.x<<10u,((a.y&0xfffffu)<<10u)|(a.x>>22u));"
         "if(e!=0){m.y|=0x40000000u;return m;}int n=62-gl_d_msb(m);e=1-n;return gl_d_shl(m,n);}"),
    ("add", "uvec2 gl_d_add(uvec2 a,uvec2 b){int ea=int(a.y>>20u)&2047;int eb=int(b.y>>20u)&2047;"
            "if(ea==2047){if(gl_d_nan(a)||(eb==2047&&(a.x!=b.x||a.y!=b.y)))return " + NAN + ";return a;}if(eb==2047)return b;"
            "uvec2 ma=uvec2(a.x<<10u,(((a.y&0xfffffu)|(ea!=0?0x100000u:0u))<<10u)|(a.x>>22u));"
            "uvec2 mb=uvec2(b.x<<10u,(((b.y&0xfffffu)|(eb!=0?0x100000u:0u))<<10u)|(b.x>>22u));"
            "if(ea==0)ea=1;if(eb==0)eb=1;int e=ea;if(ea>=eb)mb=gl_d_shr(mb,ea-eb);else{ma=gl_d_shr(ma,eb-ea);e=eb;}"
            "uint s=a.y&0x80000000u;if(s==(b.y&0x80000000u)){uint l=ma.x+mb.x;uint h=ma.y+mb.y+uint(l<ma.x);"
            "if((l|h)==0u)return uvec2(0u,s);return gl_d_norm(s,e,uvec2(l,h));}"
            "if(ma.x==mb.x&&ma.y==mb.y)return uvec2(0u,0u);"
            "if(ma.y<mb.y||(ma.y==mb.y&&ma.x<mb.x)){uvec2 t=ma;ma=mb;mb=t;s^=0x80000000u;}"
            "return gl_d_norm(s,e,uvec2(ma.x-mb.x,ma.y-mb.y-uint(ma.x<mb.x)));}"),
    ("mul", "uvec2 gl_d_mul(uvec2 a,uvec2 b){uint s=(a.y^b.y)&0x80000000u;"
            "if((a.y&0x7ff00000u)==0x7ff00000u||(b.y&0x7ff00000u)==0x7ff00000u){"
            "if(gl_d_nan(a)||gl_d_nan(b)||gl_d_zero(a)||gl_d_zero(b))return " + NAN + ";return uvec2(0u,s|0x7ff00000u);}"
            "if(gl_d_zero(a)||gl_d_zero(b))return uvec2(0u,s);int ea;int eb;uvec2 m=gl_d_open(a,ea);uvec2 n=gl_d_open(b,eb);"
            "n=uvec2(n.x<<1u,(n.y<<1u)|(n.x>>31u));uint h0;uint l0;uint h1;uint l1;uint h2;uint l2;uint h3;uint l3;"
            "umulExtended(m.x,n.x,h0,l0);umulExtended(m.x,n.y,h1,l1);umulExtended(m.y,n.x,h2,l2);umulExtended(m.y,n.y,h3,l3);"
            "uint w1=h0+l1;uint c=uint(w1<h0);w1+=l2;c+=uint(w1<l2);uint w2=h1+h2;uint k=uint(w2<h1);w2+=l3;k+=uint(w2<l3);"
            "w2+=c;k+=uint(w2<c);return gl_d_norm(s,ea+eb-1022,uvec2(w2|uint((l0|w1)!=0u),h3+k));}"),
    # Long division, 15 bits of quotient a step: each digit, from the divisor's top 17 bits plus one, is at most one short.
    ("div", "uvec2 gl_d_div(uvec2 a,uvec2 b){uint s=(a.y^b.y)&0x80000000u;bool ia=(a.y&0x7ff00000u)==0x7ff00000u;"
            "bool ib=(b.y&0x7ff00000u)==0x7ff00000u;if(gl_d_nan(a)||gl_d_nan(b)||(ia&&ib))return " + NAN + ";"
            "if(ia)return uvec2(0u,s|0x7ff00000u);if(ib)return uvec2(0u,s);if(gl_d_zero(b))return gl_d_zero(a)?" + NAN + ":uvec2(0u,s|0x7ff00000u);"
            "if(gl_d_zero(a))return uvec2(0u,s);int ea;int eb;uvec2 r=gl_d_shr(gl_d_open(a,ea),3);uvec2 d=gl_d_shr(gl_d_open(b,eb),2);"
            "uint t=(d.y>>12u)+1u;uvec2 q=uvec2(0u,0u);for(int i=0;i<4;i++){uint g=((r.y<<3u)|(r.x>>29u))/t;uint h;uint l;"
            "umulExtended(g,d.x,h,l);h+=g*d.y;r=uvec2(r.x<<15u,(r.y<<15u)|(r.x>>17u));r=uvec2(r.x-l,r.y-h-uint(r.x<l));"
            "if(r.y>d.y||(r.y==d.y&&r.x>=d.x)){r=uvec2(r.x-d.x,r.y-d.y-uint(r.x<d.x));g++;}"
            "uint w=(q.x<<15u)+g;q=uvec2(w,((q.y<<15u)|(q.x>>17u))+uint(w<g));}"
            "return gl_d_norm(s,ea-eb+1026,uvec2(q.x|uint((r.x|r.y)!=0u),q.y));}"),
    # The integer square root of the significand times 2^48, a bit a step.
    ("sqrt", "uvec2 gl_d_sqrt(uvec2 a){if(gl_d_nan(a)||gl_d_zero(a))return a;if(a.y>>31u!=0u)return " + NAN + ";if(a.y==0x7ff00000u)return a;"
             "int e;uvec2 m=gl_d_open(a,e);e-=1085;if((e&1)!=0){m=gl_d_shr(m,1);e++;}uvec2 q=uvec2(0u,0u);uvec2 r=uvec2(0u,0u);"
             "for(int i=0;i<56;i++){r=uvec2((r.x<<2u)|(m.y>>30u),(r.y<<2u)|(r.x>>30u));m=uvec2(m.x<<2u,(m.y<<2u)|(m.x>>30u));"
             "uvec2 t=uvec2((q.x<<2u)|1u,(q.y<<2u)|(q.x>>30u));q=uvec2(q.x<<1u,(q.y<<1u)|(q.x>>31u));"
             "if(r.y>t.y||(r.y==t.y&&r.x>=t.x)){r=uvec2(r.x-t.x,r.y-t.y-uint(r.x<t.x));q.x|=1u;}}"
             "return gl_d_norm(0u,e/2+1061,uvec2(q.x|uint((r.x|r.y)!=0u),q.y));}"),
    ("eq", "bool gl_d_eq(uvec2 a,uvec2 b){if(gl_d_nan(a)||gl_d_nan(b))return false;return (a.x==b.x&&a.y==b.y)||(gl_d_zero(a)&&gl_d_zero(b));}"),
    ("lt", "bool gl_d_lt(uvec2 a,uvec2 b){if(gl_d_nan(a)||gl_d_nan(b)||(gl_d_zero(a)&&gl_d_zero(b)))return false;"
           "bool n=a.y>>31u!=0u;if((a.y^b.y)>>31u!=0u)return n;if(n){uvec2 t=a;a=b;b=t;}return a.y<b.y||(a.y==b.y&&a.x<b.x);}"),
    ("le", "bool gl_d_le(uvec2 a,uvec2 b){return !gl_d_nan(a)&&!gl_d_nan(b)&&!gl_d_lt(b,a);}"),
    ("from_uint", "uvec2 gl_d_from_uint(uint v){if(v==0u)return uvec2(0u,0u);return gl_d_norm(0u,1085,uvec2(v,0u));}"),
    ("from_int", "uvec2 gl_d_from_int(int v){if(v==0)return uvec2(0u,0u);uint s=uint(v)&0x80000000u;"
                 "return gl_d_norm(s,1085,uvec2(s!=0u?0u-uint(v):uint(v),0u));}"),
    ("from_float", "uvec2 gl_d_from_float(float v){uint b=floatBitsToUint(v);uint s=b&0x80000000u;uint e=(b>>23u)&255u;uint m=b&0x7fffffu;"
                   "if(e==255u)return uvec2(m<<29u,s|0x7ff00000u|(m>>3u));"
                   "if(e==0u)return m==0u?uvec2(0u,s):gl_d_norm(s,936,uvec2(m,0u));"
                   "return uvec2(m<<29u,s|((e+896u)<<20u)|(m>>3u));}"),
    ("to_float", "float gl_d_to_float(uvec2 a){uint s=a.y&0x80000000u;int e=(int(a.y>>20u)&2047)-896;if(gl_d_nan(a))return uintBitsToFloat(s|0x7fc00000u);"
                 "if(e>=255)return uintBitsToFloat(s|0x7f800000u);uint m=0x40000000u|((a.y&0xfffffu)<<10u)|(a.x>>22u)|uint((a.x<<10u)!=0u);"
                 "if(e<-30)return uintBitsToFloat(s);if(e<1){uint n=uint(1-e);m=(m>>n)|uint((m<<(32u-n))!=0u);e=1;}"
                 "uint r=m&0x7fu;m=(m+0x40u)>>7u;if(r==0x40u)m&=0xfffffffeu;return uintBitsToFloat(s|((uint(e-1)<<23u)+m));}"),
    # Toward zero; past the integer's range, its end.
    ("to_uint", "uint gl_d_to_uint(uvec2 a){int e=(int(a.y>>20u)&2047)-1023;if(e<0||a.y>>31u!=0u||gl_d_nan(a))return 0u;if(e>31)return 0xffffffffu;"
                "return (0x80000000u|(a.y<<11u)|(a.x>>21u))>>uint(31-e);}"),
    ("to_int", "int gl_d_to_int(uvec2 a){int e=(int(a.y>>20u)&2047)-1023;if(e<0||gl_d_nan(a))return 0;bool n=a.y>>31u!=0u;"
               "if(e>30)return n?-2147483647-1:2147483647;"
               "int v=int((0x80000000u|(a.y<<11u)|(a.x>>21u))>>uint(31-e));return n?-v:v;}"),
    ("trunc", "uvec2 gl_d_trunc(uvec2 a){int e=(int(a.y>>20u)&2047)-1023;if(e<0)return uvec2(0u,a.y&0x80000000u);if(e>=52)return a;"
              "if(e<=20)return uvec2(0u,a.y&~(0xfffffu>>uint(e)));return uvec2(a.x&(0xffffffffu<<uint(52-e)),a.y);}"),
]

P, U = "packDouble2x32", "unpackDouble2x32"

# The scalar functions, bodies over the operators and gl_d_* alone.
SCALARS = [
    "double abs(double x){uvec2 p=%s(x);return %s(uvec2(p.x,p.y&0x7fffffffu));}" % (U, P),
    "double sign(double x){return x>0.0lf?1.0lf:(x<0.0lf?-1.0lf:0.0lf);}",
    "double trunc(double x){return %s(gl_d_trunc(%s(x)));}" % (P, U),
    "double floor(double x){double t=%s(gl_d_trunc(%s(x)));return x<t?t-1.0lf:t;}" % (P, U),
    "double ceil(double x){double t=%s(gl_d_trunc(%s(x)));return x>t?t+1.0lf:t;}" % (P, U),
    "double fract(double x){double t=%s(gl_d_trunc(%s(x)));return x-(x<t?t-1.0lf:t);}" % (P, U),
    "double round(double x){double t=%s(gl_d_trunc(%s(x)));double d=x-t;return d>=0.5lf?t+1.0lf:(d<=-0.5lf?t-1.0lf:t);}" % (P, U),
    "double roundEven(double x){double t=%s(gl_d_trunc(%s(x)));double d=x-t;double h=t*0.5lf;bool o=%s(gl_d_trunc(%s(h)))!=h;"
    "return d>0.5lf||(d==0.5lf&&o)?t+1.0lf:(d<-0.5lf||(d==-0.5lf&&o)?t-1.0lf:t);}" % (P, U, P, U),
    "double sqrt(double x){return %s(gl_d_sqrt(%s(x)));}" % (P, U),
    "double inversesqrt(double x){return 1.0lf/%s(gl_d_sqrt(%s(x)));}" % (P, U),
    "bool isnan(double x){return gl_d_nan(%s(x));}" % U,
    "bool isinf(double x){uvec2 p=%s(x);return p.x==0u&&(p.y&0x7fffffffu)==0x7ff00000u;}" % U,
    "double min(double x,double y){return y<x?y:x;}",
    "double max(double x,double y){return x<y?y:x;}",
    "double clamp(double x,double a,double b){double t=x<a?a:x;return b<t?b:t;}",
    "double mix(double x,double y,double a){return x*(1.0lf-a)+y*a;}",
    "double mix(double x,double y,bool a){return a?y:x;}",
    "double step(double e,double x){return x<e?0.0lf:1.0lf;}",
    "double smoothstep(double a,double b,double x){double t=(x-a)/(b-a);t=t<0.0lf?0.0lf:(t>1.0lf?1.0lf:t);return t*t*(3.0lf-2.0lf*t);}",
    "double mod(double x,double y){double q=x/y;double t=%s(gl_d_trunc(%s(q)));return x-y*(q<t?t-1.0lf:t);}" % (P, U),
    "double modf(double x,out double i){i=%s(gl_d_trunc(%s(x)));return x-i;}" % (P, U),
    "double fma(double a,double b,double c){return a*b+c;}",
    "double frexp(double x,out int e){uvec2 p=%s(x);e=0;if(gl_d_zero(p)||(p.y&0x7ff00000u)==0x7ff00000u)return x;"
    "uvec2 m=gl_d_open(p,e);e-=1022;return %s(gl_d_pack(p.y&0x80000000u,1022,m));}" % (U, P),
    "double ldexp(double x,int n){uvec2 p=%s(x);if(gl_d_zero(p)||(p.y&0x7ff00000u)==0x7ff00000u)return x;int e;uvec2 m=gl_d_open(p,e);"
    "return %s(gl_d_pack(p.y&0x80000000u,e+(n<-4200?-4200:(n>4200?4200:n)),m));}" % (U, P),
    "double length(double x){uvec2 p=%s(x);return %s(uvec2(p.x,p.y&0x7fffffffu));}" % (U, P),
    "double distance(double a,double b){uvec2 p=%s(a-b);return %s(uvec2(p.x,p.y&0x7fffffffu));}" % (U, P),
    "double dot(double a,double b){return a*b;}",
    "double normalize(double x){return x>0.0lf?1.0lf:(x<0.0lf?-1.0lf:x/x);}",
    "double faceforward(double n,double i,double r){return r*i<0.0lf?n:-n;}",
    "double reflect(double i,double n){return i-2.0lf*(n*i)*n;}",
    "double refract(double i,double n,double eta){double d=n*i;double k=1.0lf-eta*eta*(1.0lf-d*d);"
    "return k<0.0lf?0.0lf:eta*i-(eta*d+%s(gl_d_sqrt(%s(k))))*n;}" % (P, U),
]

# The functions a vector's lanes take one by one: name, result (D a double, B a bool), parameters (D, I, B a lane of a
# vector; d a scalar; O and J an out double's and int's lane).
LANES = [(n, "D", "D") for n in ("abs", "sign", "trunc", "floor", "ceil", "fract", "round", "roundEven", "sqrt", "inversesqrt")] + [
    ("isnan", "B", "D"), ("isinf", "B", "D"), ("min", "D", "DD"), ("min", "D", "Dd"), ("max", "D", "DD"), ("max", "D", "Dd"),
    ("clamp", "D", "DDD"), ("clamp", "D", "Ddd"), ("mix", "D", "DDD"), ("mix", "D", "DDd"), ("mix", "D", "DDB"), ("step", "D", "DD"),
    ("step", "D", "dD"), ("smoothstep", "D", "DDD"), ("smoothstep", "D", "ddD"), ("mod", "D", "DD"), ("mod", "D", "Dd"), ("modf", "D", "DO"),
    ("fma", "D", "DDD"), ("frexp", "D", "DJ"), ("ldexp", "D", "DI")]
RELATIONS = [("lessThan", "<"), ("lessThanEqual", "<="), ("greaterThan", ">"), ("greaterThanEqual", ">="), ("equal", "=="), ("notEqual", "!=")]


def functions():
    lines = ["double packDouble2x32(uvec2 v);", "uvec2 unpackDouble2x32(double v);"]
    out = list(SCALARS)
    kinds = {"D": "dvec%d", "I": "ivec%d", "B": "bvec%d", "d": "double", "O": "out dvec%d", "J": "out ivec%d"}
    for name, result, params in LANES:
        for n in (2, 3, 4):
            declared = ",".join(f"{kinds[p] % n if '%' in kinds[p] else kinds[p]} {'abc'[k]}" for k, p in enumerate(params))
            lanes = ",".join(f"{name}({','.join('abc'[k] + ('' if p == 'd' else '.' + lane) for k, p in enumerate(params))})" for lane in "xyzw"[:n])
            made = ("dvec%d" if result == "D" else "bvec%d") % n
            out.append(f"{made} {name}({declared}){{return {made}({lanes});}}")
    for name, op in RELATIONS:
        for n in (2, 3, 4):
            out.append(f"bvec{n} {name}(dvec{n} a,dvec{n} b){{return bvec{n}({','.join(f'a.{l}{op}b.{l}' for l in 'xyzw'[:n])});}}")
    for n in (2, 3, 4):
        v = f"dvec{n}"
        dot = lambda a, b: "+".join(f"{a}.{l}*{b}.{l}" for l in "xyzw"[:n])
        root_of = lambda e: f"{P}(gl_d_sqrt({U}({e})))"
        out += [f"double dot({v} a,{v} b){{return {dot('a', 'b')};}}",
                f"double length({v} a){{return {root_of(dot('a', 'a'))};}}",
                f"double distance({v} a,{v} b){{{v} c=a-b;return {root_of(dot('c', 'c'))};}}",
                f"{v} normalize({v} a){{return a/{root_of(dot('a', 'a'))};}}",
                f"{v} faceforward({v} n,{v} i,{v} r){{return {dot('r', 'i')}<0.0lf?n:-n;}}",
                f"{v} reflect({v} i,{v} n){{return i-(2.0lf*({dot('n', 'i')}))*n;}}",
                f"{v} refract({v} i,{v} n,double eta){{double d={dot('n', 'i')};double k=1.0lf-eta*eta*(1.0lf-d*d);"
                f"if(k<0.0lf)return {v}(0.0lf);return eta*i-(eta*d+{root_of('k')})*n;}}"]
    out.append("dvec3 cross(dvec3 a,dvec3 b){return dvec3(a.y*b.z-b.y*a.z,a.z*b.x-b.z*a.x,a.x*b.y-b.x*a.y);}")
    shape = lambda c, r: f"dmat{c}" if c == r else f"dmat{c}x{r}"
    for c in (2, 3, 4):
        for r in (2, 3, 4):
            m = shape(c, r)
            out.append(f"{m} matrixCompMult({m} a,{m} b){{return {m}({','.join(f'a[{k}]*b[{k}]' for k in range(c))});}}")
            out.append(f"{m} outerProduct(dvec{r} a,dvec{c} b){{return {m}({','.join(f'a*b.{l}' for l in 'xyzw'[:c])});}}")
            out.append(f"{shape(r, c)} transpose({m} a){{return {shape(r, c)}({','.join(f'a[{k}].{l}' for l in 'xyzw'[:r] for k in range(c))});}}")
    out += ["double determinant(dmat2 m){return m[0].x*m[1].y-m[1].x*m[0].y;}",
            "double determinant(dmat3 m){return m[0].x*(m[1].y*m[2].z-m[2].y*m[1].z)-m[1].x*(m[0].y*m[2].z-m[2].y*m[0].z)+m[2].x*(m[0].y*m[1].z-m[1].y*m[0].z);}",
            "dmat2 inverse(dmat2 m){double d=1.0lf/(m[0].x*m[1].y-m[1].x*m[0].y);return dmat2(m[1].y*d,-m[0].y*d,-m[1].x*d,m[0].x*d);}",
            "dmat3 inverse(dmat3 m){double a=m[1].y*m[2].z-m[2].y*m[1].z;double b=m[2].y*m[0].z-m[0].y*m[2].z;double c=m[0].y*m[1].z-m[1].y*m[0].z;"
            "double d=1.0lf/(m[0].x*a+m[1].x*b+m[2].x*c);return dmat3(a*d,b*d,c*d,(m[2].x*m[1].z-m[1].x*m[2].z)*d,(m[0].x*m[2].z-m[2].x*m[0].z)*d,"
            "(m[1].x*m[0].z-m[0].x*m[1].z)*d,(m[1].x*m[2].y-m[2].x*m[1].y)*d,(m[2].x*m[0].y-m[0].x*m[2].y)*d,(m[0].x*m[1].y-m[1].x*m[0].y)*d);}"]
    # A dmat4's: the 2x2 minors of its first two columns (s) and its last two (c).
    minors = "".join(f"double {name}{k}=m[{p}].{i}*m[{q}].{j}-m[{q}].{i}*m[{p}].{j};" for name, p, q in (("s", 0, 1), ("c", 2, 3))
                     for k, (i, j) in enumerate(("xy", "xz", "xw", "yz", "yw", "zw")))
    whole = "s0*c5-s1*c4+s2*c3+s3*c2-s4*c1+s5*c0"
    out.append(f"double determinant(dmat4 m){{{minors}return {whole};}}")
    # Column j, row i of the inverse is the cofactor of row j, column i of m.
    cofactors = ["m[1].y*c5-m[1].z*c4+m[1].w*c3", "-m[0].y*c5+m[0].z*c4-m[0].w*c3", "m[3].y*s5-m[3].z*s4+m[3].w*s3", "-m[2].y*s5+m[2].z*s4-m[2].w*s3",
                 "-m[1].x*c5+m[1].z*c2-m[1].w*c1", "m[0].x*c5-m[0].z*c2+m[0].w*c1", "-m[3].x*s5+m[3].z*s2-m[3].w*s1", "m[2].x*s5-m[2].z*s2+m[2].w*s1",
                 "m[1].x*c4-m[1].y*c2+m[1].w*c0", "-m[0].x*c4+m[0].y*c2-m[0].w*c0", "m[3].x*s4-m[3].y*s2+m[3].w*s0", "-m[2].x*s4+m[2].y*s2-m[2].w*s0",
                 "-m[1].x*c3+m[1].y*c1-m[1].z*c0", "m[0].x*c3-m[0].y*c1+m[0].z*c0", "-m[3].x*s3+m[3].y*s1-m[3].z*s0", "m[2].x*s3-m[2].y*s1+m[2].z*s0"]
    order = [cofactors[4 * r + c] for c in range(4) for r in range(4)]
    out.append(f"dmat4 inverse(dmat4 m){{{minors}double d=1.0lf/({whole});return dmat4({','.join(f'({e})*d' for e in order)});}}")
    return lines, out


def written():
    packing, lines = functions()
    text = ["import core", "",
            "// GLSL 4.00's doubles as pairs of uints, written by tools/glsl_double_builtins.py: do not edit. A line is a",
            "// function. glsl_double_primitives are parsed, in order, in each shader that has doubles; glsl_double_builtins as it names",
            "// them. glsl_d_* are the primitives the lowering calls for operators and conversions, by their place in the table.", ""]
    names = [(name, k + len(packing)) for k, (name, _) in enumerate(PRIMITIVES) if name]
    text += [f"let glsl_d_{name}: Int = {k}" for name, k in names]
    text += [f"const glsl_d_count: Int = {len(packing) + len(PRIMITIVES)}"]
    def table(name, all_lines):
        return ["", f"let {name}: [StaticString; {len(all_lines)}] = ["] + \
            [f'    "{l}"' + ("," if k + 1 < len(all_lines) else "]") for k, l in enumerate(all_lines)]
    text += table("glsl_double_primitives", packing + [f for _, f in PRIMITIVES])
    text += table("glsl_double_builtins", lines)
    return "\n".join(text) + "\n"


TEST = r"""
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
typedef uint32_t uint;
struct uvec2 { uint x, y; uvec2() {} uvec2(uint a, uint b) : x(a), y(b) {} };
static int findMSB(uint v) { return v ? 31 - __builtin_clz(v) : -1; }
static void umulExtended(uint a, uint b, uint& h, uint& l) { uint64_t p = uint64_t(a) * b; h = uint(p >> 32); l = uint(p); }
static uint floatBitsToUint(float f) { uint u; memcpy(&u, &f, 4); return u; }
static float uintBitsToFloat(uint u) { float f; memcpy(&f, &u, 4); return f; }
FUNCTIONS
static uvec2 of(double d) { uint64_t u; memcpy(&u, &d, 8); return uvec2(uint(u), uint(u >> 32)); }
static double to(uvec2 v) { uint64_t u = uint64_t(v.y) << 32 | v.x; double d; memcpy(&d, &u, 8); return d; }
static bool same(double a, double b) { return (a != a && b != b) || memcmp(&a, &b, 8) == 0; }
static int bad = 0;
static void check(const char* what, double a, double b, double got, double want) {
    if (same(got, want)) return;
    if (bad++ < 20) printf("%s(%a, %a) = %a, not %a\n", what, a, b, got, want);
}
int main() {
    std::mt19937_64 r(1);
    const double fixed[] = {0.0, -0.0, 1, -1, 0.5, 1.5, 2.5, 3, 1e308, -1e308, 5e-324, -5e-324, 2.2250738585072014e-308, 2.225073858507201e-308, INFINITY, -INFINITY,
        NAN, 0.1, 1.0 / 3, 9007199254740991.0, 9007199254740992.0, 4503599627370495.5, 0.49999999999999994, 4294967295.0, 4294967296.0, 2147483648.0, -2147483648.0,
        -2147483649.0, 3.4028234663852886e38, 3.4028235677973366e38, 1.1754943508222875e-38, 1.401298464324817e-45, 7.006492321624085e-46};
    const int F = sizeof fixed / sizeof *fixed;
    auto value = [&](long i) -> double {
        uint64_t u = r();
        double d;
        switch (i % 5) {
            case 0: memcpy(&d, &u, 8); return d;                                                      // any bits
            case 1: return double(int64_t(u)) / double(1ull << (r() % 63));
            case 2: u = (u & 0x800fffffffffffffull) | ((1000ull + r() % 50) << 52); memcpy(&d, &u, 8); return d;  // near 1
            case 3: u &= 0x801fffffffffffffull; memcpy(&d, &u, 8); return d;                          // denormals and the least normals
            default: return fixed[u % F];
        }
    };
    const long N = 20000000;
    for (long i = 0; i < N; i++) {
        double a = value(i), b = i % 7 == 0 ? a : value(r() % 5);
        if (i % 11 == 0) b = nextafter(a, b);
        if (i < F * F) { a = fixed[i % F]; b = fixed[i / F]; }
        uvec2 p = of(a), q = of(b);
        check("add", a, b, to(gl_d_add(p, q)), a + b);
        check("sub", a, b, to(gl_d_add(p, uvec2(q.x, q.y ^ 0x80000000u))), a - b);
        check("mul", a, b, to(gl_d_mul(p, q)), a * b);
        check("div", a, b, to(gl_d_div(p, q)), a / b);
        if (i % 8 == 0 || i < F * F) check("sqrt", a, 0, to(gl_d_sqrt(p)), sqrt(a));
        check("trunc", a, 0, to(gl_d_trunc(p)), trunc(a));
        check("eq", a, b, gl_d_eq(p, q), a == b);
        check("lt", a, b, gl_d_lt(p, q), a < b);
        check("le", a, b, gl_d_le(p, q), a <= b);
        check("to_float", a, 0, gl_d_to_float(p), float(a));
        float f = uintBitsToFloat(uint(r()));
        check("from_float", f, 0, to(gl_d_from_float(f)), f);
        uint u = uint(r()) >> (r() % 32);
        check("from_uint", u, 0, to(gl_d_from_uint(u)), u);
        check("from_int", int(u), 0, to(gl_d_from_int(int(u))), int(u));
        check("to_int", a, 0, gl_d_to_int(p), a != a ? 0 : a >= 2147483647.0 ? 2147483647 : a <= -2147483648.0 ? -2147483648.0 : int(a));
        check("to_uint", a, 0, gl_d_to_uint(p), a != a || a <= 0 ? 0 : a >= 4294967295.0 ? 4294967295u : uint(a));
    }
    printf(bad ? "%d wrong\n" : "the arithmetic agrees with the CPU's doubles\n", bad);
    return bad != 0;
}
"""


def test():
    source = TEST.replace("FUNCTIONS", "\n".join("static " + re.sub(r"\bout (int|uint) ", r"\1& ", f) for _, f in PRIMITIVES))
    with tempfile.TemporaryDirectory() as directory:
        path = pathlib.Path(directory)
        (path / "doubles.cpp").write_text(source)
        subprocess.run(["clang++", "-O2", "-ffp-contract=off", "-w", path / "doubles.cpp", "-o", path / "doubles"], check=True)
        return subprocess.run([path / "doubles"]).returncode


if "--test" in sys.argv:
    sys.exit(test())
if "--check" in sys.argv:
    if not output.exists() or output.read_text() != written():
        sys.exit(f"{output.relative_to(root)} is out of date: run tools/glsl_double_builtins.py")
else:
    output.write_text(written())
