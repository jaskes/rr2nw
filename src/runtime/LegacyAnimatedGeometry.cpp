#include "LegacyAnimatedGeometry.h"
#include "PolygonTriangulation.h"
#include "RecoveredStaticMechanismRuntime.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

#define LAST_H__SCENE
#include "game.h"

void PortalCallback(CViewObjectBaseSet*, CViewObjectBase*, CViewObjectRef*);

namespace rr2nw::physics {
namespace {
constexpr double kTolerance = 1e-7;
using Vertices = std::vector<Point3>;
Point3 Add(Point3 a, Point3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Point3 Sub(Point3 a, Point3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Point3 Mul(Point3 a, double b) { return {a.x*b,a.y*b,a.z*b}; }
double Dot(Point3 a, Point3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Point3 Cross(Point3 a, Point3 b) {
  return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
double Length(Point3 p) { return std::sqrt(Dot(p,p)); }
Point3 Unit(Point3 p) {
  const double length = Length(p);
  if (!std::isfinite(length) || length < kTolerance)
    throw std::runtime_error("animated geometry has no stable basis");
  return Mul(p,1/length);
}
Point3 Point(const CFVector3& p) { return {p.x,p.y,p.z}; }
Point3 Point(const SRecoveredMechanismVertex& p) { return {p.x,p.y,p.z}; }
void Check(Point3 p) {
  if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
      std::abs(p.x)>1e7 || std::abs(p.y)>1e7 || std::abs(p.z)>1e7)
    throw std::runtime_error("invalid animated geometry coordinate");
}
double Component(Point3 p, unsigned i) { return i==0 ? p.x : i==1 ? p.y : p.z; }
Point3 Components(const double p[3]) { return {p[0],p[1],p[2]}; }
StaticPlacement Identity() {
  StaticPlacement p{};
  for (int i=0; i<3; ++i) p.transform[i][i]=1;
  return p;
}

struct Basis {
  std::size_t b=0,c=0;
  std::array<Point3,3> axes{};
};
Basis MakeBasis(const Vertices& vertices) {
  if (vertices.size()<3) throw std::runtime_error("animated body has fewer than three vertices");
  Basis result;
  double longest=0,area=0;
  for (std::size_t i=1; i<vertices.size(); ++i) {
    const double distance=Length(Sub(vertices[i],vertices[0]));
    if (distance>longest) { longest=distance; result.b=i; }
  }
  result.axes[0]=Unit(Sub(vertices[result.b],vertices[0]));
  for (std::size_t i=1; i<vertices.size(); ++i) {
    const auto cross=Cross(result.axes[0],Sub(vertices[i],vertices[0]));
    const double distance=Length(cross);
    if (distance>area) { area=distance; result.c=i; result.axes[2]=cross; }
  }
  result.axes[2]=Unit(result.axes[2]);
  result.axes[1]=Cross(result.axes[2],result.axes[0]);
  return result;
}

std::shared_ptr<const LegacyAnimatedBodySource> BodySource(
    CViewObjectBase& base, int bodyIndex,
    const std::vector<SRecoveredMechanismVertex>* original) {
  auto result=std::make_shared<LegacyAnimatedBodySource>();
  std::map<const CFVector3*,std::uint32_t> baseIndices;
  for (int v=0; v<base.NumVertices(); ++v)
    baseIndices.emplace(base.GetVertexPtr(v),static_cast<std::uint32_t>(v));
  const auto& body=base.GetBody(bodyIndex);
  if (body.FirstBumpFigure()!=0 || body.FirstCutFigure()!=body.FigureCount())
    throw std::runtime_error("unsupported animated collision face range");
  std::map<std::uint32_t,std::uint32_t> indices;
  for (int f=0; f<body.FigureCount(); ++f) {
    const auto& face=body.Figure(f);
    std::vector<std::uint32_t> corners;
    for (int v=0; v<face.VertexCount(); ++v) {
      const auto found=baseIndices.find(&face.Vertex(v));
      if (found==baseIndices.end()) throw std::runtime_error("animated face vertex is outside its base");
      const auto sourceIndex=found->second;
      auto local=indices.find(sourceIndex);
      if (local==indices.end()) {
        local=indices.emplace(sourceIndex,static_cast<std::uint32_t>(result->mesh.vertices.size())).first;
        const auto point=original ? Point(original->at(sourceIndex)) : Point(face.Vertex(v));
        Check(point);
        result->mesh.vertices.push_back(point);
        result->baseVertexIndices.push_back(sourceIndex);
      }
      corners.push_back(local->second);
    }
    // A resizing primitive uses its six authored planes to prove its shape.
    // Only the polygon prefix contributes triangles to a fixed or rigid mesh.
    if (f>=body.ViewFigureCount()) {
      result->faces.push_back(std::move(corners));
      continue;
    }
    std::vector<Point3> contour;
    for (const auto corner:corners) contour.push_back(result->mesh.vertices[corner]);
    PolygonTriangulation polygon;
    try {
      if (contour.size()>=3) polygon=TriangulatePolygon(contour,NonplanarPolicy::TriangulateProjectedContour);
      else polygon.preservedFan=true;
    }
    catch (const std::exception& error) {
      throw std::runtime_error("animated polygon body="+std::to_string(bodyIndex)+
          " face="+std::to_string(f)+": "+error.what());
    }
    result->degenerateTriangles+=static_cast<std::uint32_t>(polygon.degenerateOutputTriangles);
    result->retriangulatedFigures+=!polygon.preservedFan;
    result->projectedNonplanarFigures+=polygon.projectedNonplanar;
    for (const auto triangle:polygon.triangles)
      result->mesh.triangles.push_back({corners[triangle.a],corners[triangle.b],corners[triangle.c]});
    result->faces.push_back(std::move(corners));
  }
  return result;
}

struct BoxProof {
  std::array<Point3,3> axes{};
  std::vector<unsigned> corners;
  std::array<std::array<std::size_t,2>,4> oppositeCaps{};
  Point3 capNormal{};
  unsigned changingAxis=0;
};

double CapSeparation(const Vertices& vertices,const BoxProof& proof) {
  double separation=0;
  for (const auto& pair:proof.oppositeCaps) {
    const auto& a=vertices[pair[0]];
    const auto& b=vertices[pair[1]];
    separation=(std::max)(separation,std::abs(Dot(Sub(a,b),proof.capNormal)));
  }
  return separation;
}

BoxProof ProveBox(const LegacyAnimatedBodySource& source,
                 const std::vector<bool>& moved,
                 const SRecoveredMechanismModifierGeometry& modifier,
                 LegacyAnimatedPart& descriptor) {
  const auto& vertices=source.mesh.vertices;
  if (vertices.size()!=8 || source.faces.size()!=6)
    throw std::runtime_error("partial animation is not an eight-vertex six-face box");
  std::set<std::uint32_t> neighbours;
  for (const auto& face:source.faces) {
    if (face.size()!=4 || std::set<std::uint32_t>(face.begin(),face.end()).size()!=4)
      throw std::runtime_error("resizing box face does not have four distinct corners");
    for (unsigned i=0; i<4; ++i)
      if (face[i]==0) { neighbours.insert(face[(i+1)%4]); neighbours.insert(face[(i+3)%4]); }
  }
  if (neighbours.size()!=3) throw std::runtime_error("resizing box has invalid edge incidence");
  BoxProof result;
  unsigned axis=0;
  for (const auto index:neighbours) result.axes[axis++]=Unit(Sub(vertices[index],vertices[0]));
  for (unsigned i=0; i<3; ++i)
    for (unsigned j=i+1; j<3; ++j)
      if (std::abs(Dot(result.axes[i],result.axes[j]))>kTolerance)
        throw std::runtime_error("partial animation has a sheared box");
  if (Dot(Cross(result.axes[0],result.axes[1]),result.axes[2])<0)
    std::swap(result.axes[1],result.axes[2]);
  double extent[3]={};
  for (const auto p:vertices)
    for (unsigned i=0; i<3; ++i)
      extent[i]=(std::max)(extent[i],Dot(Sub(p,vertices[0]),result.axes[i]));
  std::set<unsigned> corners;
  for (const auto p:vertices) {
    unsigned corner=0;
    Point3 expected=vertices[0];
    for (unsigned i=0; i<3; ++i) {
      if (extent[i]<kTolerance) throw std::runtime_error("reference resizing box has zero extent");
      const double coordinate=Dot(Sub(p,vertices[0]),result.axes[i]);
      if (coordinate>extent[i]*0.5) { corner|=1u<<i; expected=Add(expected,Mul(result.axes[i],extent[i])); }
    }
    if (Length(Sub(expected,p))>kTolerance)
      throw std::runtime_error("partial animation vertices do not form an exact box");
    result.corners.push_back(corner);
    corners.insert(corner);
  }
  if (corners.size()!=8) throw std::runtime_error("resizing box has duplicate corners");
  std::set<unsigned> planes;
  for (const auto& face:source.faces) {
    unsigned plane=6;
    for (unsigned i=0; i<3; ++i) {
      const unsigned side=(result.corners[face[0]]>>i)&1u;
      bool same=true;
      for (const auto index:face) same=same && (((result.corners[index]>>i)&1u)==side);
      if (same) plane=2*i+side;
    }
    if (plane==6 || !planes.insert(plane).second)
      throw std::runtime_error("resizing box has incomplete boundary planes");
    for (unsigned i=0; i<4; ++i) {
      const unsigned difference=result.corners[face[i]]^result.corners[face[(i+1)%4]];
      if (difference!=1 && difference!=2 && difference!=4)
        throw std::runtime_error("resizing box has a crossed boundary face");
    }
  }
  bool capFound=false;
  unsigned movingSide=0;
  for (unsigned i=0; i<3; ++i)
    for (unsigned side=0; side<2; ++side) {
      bool matches=true;
      for (unsigned v=0; v<8; ++v)
        matches=matches && (moved[v]==(((result.corners[v]>>i)&1u)==side));
      if (matches) { result.changingAxis=i; movingSide=side; capFound=true; }
    }
  if (!capFound) throw std::runtime_error("partial box modifier does not move exactly one cap");
  unsigned pair=0;
  const unsigned capMask=1u<<result.changingAxis;
  for (std::size_t v=0; v<result.corners.size(); ++v) {
    if (result.corners[v]&capMask) continue;
    const auto opposite=std::find(result.corners.begin(),result.corners.end(),result.corners[v]^capMask);
    result.oppositeCaps[pair++]={{v,static_cast<std::size_t>(opposite-result.corners.begin())}};
  }
  const auto translation=Point(modifier.translationAxis);
  result.capNormal=Unit(translation);
  const double projection=Dot(translation,result.axes[result.changingAxis]);
  if (Length(Sub(translation,Mul(result.axes[result.changingAxis],projection)))>kTolerance)
    throw std::runtime_error("partial box modifier shears its cap");
  double low=projection*modifier.minimumTranslation, high=projection*modifier.maximumTranslation;
  if (!movingSide) { low=-low; high=-high; }
  if (low>high) std::swap(low,high);
  descriptor.minimumChangingExtent=extent[result.changingAxis]+low;
  descriptor.maximumChangingExtent=extent[result.changingAxis]+high;
  if (descriptor.minimumChangingExtent < -kTolerance)
    throw std::runtime_error("animated box inverts within its full formula interval");
  descriptor.minimumChangingExtent=(std::max)(0.0,descriptor.minimumChangingExtent);
  descriptor.referenceBox.axes=result.axes;
  descriptor.referenceBox.halfExtents=Mul(Components(extent),0.5);
  descriptor.referenceBox.center=vertices[0];
  for (unsigned i=0; i<3; ++i)
    descriptor.referenceBox.center=Add(descriptor.referenceBox.center,Mul(result.axes[i],extent[i]*0.5));
  return result;
}

void ProveSheet(const LegacyAnimatedBodySource& source) {
  if (source.faces.size()!=2 || source.faces[0].size()!=source.faces[1].size())
    throw std::runtime_error("flag body is not an explicit double-sided sheet");
  const auto& a=source.faces[0]; const auto& b=source.faces[1];
  bool reversed=false;
  for (std::size_t offset=0; offset<b.size(); ++offset) {
    bool match=true;
    for (std::size_t i=0; i<a.size(); ++i) match=match && a[i]==b[(offset+b.size()-i)%b.size()];
    reversed=reversed || match;
  }
  if (!reversed) throw std::runtime_error("flag sheet faces do not have opposite winding");
  const auto basis=MakeBasis(source.mesh.vertices);
  for (const auto p:source.mesh.vertices)
    if (std::abs(Dot(Sub(p,source.mesh.vertices[0]),basis.axes[2]))>kTolerance)
      throw std::runtime_error("reference flag body is not a zero-volume sheet");
}
}  // namespace

struct LegacyAnimatedGeometry::Impl {
  struct Proof { Basis basis; BoxProof box; };
  struct Binding { CViewObjectRef* reference; std::vector<std::size_t> parts; };
  std::vector<LegacyAnimatedPart> parts;
  std::vector<Proof> proofs;
  std::map<std::uint32_t,Binding> bindings;
};

LegacyAnimatedGeometry::LegacyAnimatedGeometry(CViewScene& scene):impl_(new Impl) {
  std::map<std::pair<CViewObjectBase*,int>,std::shared_ptr<const LegacyAnimatedBodySource>> sources;
  const auto& placements=scene.StaticPlacements();
  for (std::size_t p=0; p<placements.size(); ++p) {
    auto* reference=placements[p].object;
    const auto callback=reference->GetAnimationCallback();
    if (!callback || callback==PortalCallback) continue;
    const auto* mechanism=RecoveredStaticMechanism_Geometry(reference);
    if (!mechanism || !mechanism->source)
      throw std::runtime_error("animated placement has no admitted mechanism descriptor");
    auto& binding=impl_->bindings[static_cast<std::uint32_t>(p)];
    binding.reference=reference;
    auto& model=*reference->Model();
    for (int s=0; s<model.NumBaseSets(); ++s) {
      auto& base=model.BaseSet(s).Base(0);
      const bool affected=&base==mechanism->base;
      for (int b=0; b<base.NumBodies(); ++b) {
        if (!base.GetBody(b).ViewFigureCount()) continue;
        LegacyAnimatedPart part;
        part.key={static_cast<std::uint32_t>(p),static_cast<std::uint32_t>(s),static_cast<std::uint32_t>(b)};
        part.mechanismName=mechanism->name;
        const auto key=std::make_pair(&base,b);
        auto source=sources.find(key);
        if (source==sources.end()) source=sources.emplace(key,BodySource(base,b,affected ? &mechanism->source->vertices : nullptr)).first;
        part.source=source->second;
        for (unsigned row=0; row<3; ++row)
          for (unsigned col=0; col<4; ++col) part.placement.transform[row][col]=reference->GetDir().m[row][col];
        ValidatePlacement(part.placement);
        Impl::Proof proof;
        std::vector<std::pair<std::size_t,std::vector<bool>>> touching;
        bool partial=false;
        if (affected) for (std::size_t m=0; m<mechanism->source->modifiers.size(); ++m) {
          const auto& modifier=mechanism->source->modifiers[m];
          std::vector<bool> moved;
          unsigned count=0;
          for (const auto index:part.source->baseVertexIndices) {
            const bool member=std::find(modifier.vertexIndices.begin(),modifier.vertexIndices.end(),index)!=modifier.vertexIndices.end();
            moved.push_back(member); count+=member ? 1u : 0u;
          }
          if (count) { partial=partial || count!=moved.size(); touching.emplace_back(m,std::move(moved)); }
        }
        if (touching.empty()) part.kind=LegacyAnimatedPartKind::Fixed;
        else if (!partial) { part.kind=LegacyAnimatedPartKind::Rigid; proof.basis=MakeBasis(part.source->mesh.vertices); }
        else if (mechanism->flagSheet) { ProveSheet(*part.source); part.kind=LegacyAnimatedPartKind::CosmeticFlag; }
        else {
          if (touching.size()!=1) throw std::runtime_error("partially animated body combines unsupported modifiers");
          const auto& modifier=mechanism->source->modifiers[touching[0].first];
          if (modifier.motion!=SRecoveredMechanismModifierGeometry::Motion::Translation)
            throw std::runtime_error("partially animated body has no bounded translation proof");
          part.kind=LegacyAnimatedPartKind::ResizingBox;
          proof.box=ProveBox(*part.source,touching[0].second,modifier,part);
        }
        binding.parts.push_back(impl_->parts.size());
        impl_->parts.push_back(std::move(part));
        impl_->proofs.push_back(std::move(proof));
      }
    }
  }
}

LegacyAnimatedGeometry::~LegacyAnimatedGeometry()=default;
LegacyAnimatedGeometry::LegacyAnimatedGeometry(LegacyAnimatedGeometry&&) noexcept=default;
LegacyAnimatedGeometry& LegacyAnimatedGeometry::operator=(LegacyAnimatedGeometry&&) noexcept=default;
const std::vector<LegacyAnimatedPart>& LegacyAnimatedGeometry::Parts() const { return impl_->parts; }
std::vector<std::uint32_t> LegacyAnimatedGeometry::PlacementIndices() const {
  std::vector<std::uint32_t> result;
  for (const auto& binding:impl_->bindings) result.push_back(binding.first);
  return result;
}

std::vector<LegacyAnimatedPartSample> LegacyAnimatedGeometry::SamplePlacement(
    std::uint32_t scenePlacement,double authoredTime) const {
  if (!std::isfinite(authoredTime)) throw std::runtime_error("non-finite authored animation time");
  const auto found=impl_->bindings.find(scenePlacement);
  if (found==impl_->bindings.end()) throw std::runtime_error("unknown animated scene placement");
  const auto* mechanism=RecoveredStaticMechanism_Geometry(found->second.reference);
  if (!mechanism) throw std::runtime_error("animated geometry outlived its mechanism bindings");
  const auto sampled=RecoveredStaticMechanism_SampleVertices(found->second.reference,authoredTime);
  std::vector<LegacyAnimatedPartSample> result;
  for (const auto index:found->second.parts) {
    const auto& part=impl_->parts[index];
    const auto& proof=impl_->proofs[index];
    LegacyAnimatedPartSample sample;
    sample.key=part.key; sample.kind=part.kind; sample.rigidDelta=Identity();
    const auto& original=part.source->mesh.vertices;
    Vertices current;
    current.reserve(original.size());
    for (std::size_t v=0; v<original.size(); ++v) {
      const auto point=part.key.baseSet==0 ? Point(sampled.at(part.source->baseVertexIndices[v])) : original[v];
      Check(point); current.push_back(point);
    }
    if (part.kind==LegacyAnimatedPartKind::CosmeticFlag) sample.sheetVertices=current;
    else if (part.kind==LegacyAnimatedPartKind::ResizingBox) {
      sample.box.axes=proof.box.axes;
      double low[3]={},high[3]={};
      for (unsigned axis=0; axis<3; ++axis) {
        low[axis]=high[axis]=Dot(current[0],proof.box.axes[axis]);
        for (const auto point:current) {
          const auto coordinate=Dot(point,proof.box.axes[axis]);
          low[axis]=(std::min)(low[axis],coordinate); high[axis]=(std::max)(high[axis],coordinate);
        }
        sample.box.center=Add(sample.box.center,Mul(proof.box.axes[axis],(low[axis]+high[axis])*0.5));
      }
      double extent[3]={high[0]-low[0],high[1]-low[1],high[2]-low[2]};
      // Compare normal separation, without an early-opening epsilon. Retail
      // door cap pairs retain tangential coordinate noise around 1e-30 even
      // when their normal separation is exactly zero. Subtract before taking
      // the dot product so large coordinate cancellation cannot close a gap.
      const auto changingAxis=proof.box.changingAxis;
      extent[changingAxis]=CapSeparation(current,proof.box);
      sample.box.empty=extent[changingAxis]==0;
      const auto midpoint=(low[changingAxis]+high[changingAxis])*0.5;
      low[changingAxis]=midpoint-extent[changingAxis]*0.5;
      high[changingAxis]=midpoint+extent[changingAxis]*0.5;
      sample.box.halfExtents=Mul(Components(extent),0.5);
      if (extent[proof.box.changingAxis]<part.minimumChangingExtent-kTolerance ||
          extent[proof.box.changingAxis]>part.maximumChangingExtent+kTolerance)
        throw std::runtime_error("sampled box escaped its full formula interval");
      for (std::size_t v=0; v<current.size(); ++v) {
        Point3 expected{};
        for (unsigned axis=0; axis<3; ++axis)
          expected=Add(expected,Mul(proof.box.axes[axis],(proof.box.corners[v]&(1u<<axis)) ? high[axis] : low[axis]));
        sample.maximumVertexError=(std::max)(sample.maximumVertexError,Length(Sub(expected,current[v])));
      }
    } else {
      if (part.kind==LegacyAnimatedPartKind::Rigid) {
        const auto u=Unit(Sub(current[proof.basis.b],current[0]));
        const auto n=Unit(Cross(u,Sub(current[proof.basis.c],current[0])));
        const std::array<Point3,3> axes{{u,Cross(n,u),n}};
        for (unsigned row=0; row<3; ++row)
          for (unsigned col=0; col<3; ++col) {
            double value=0;
            for (unsigned a=0; a<3; ++a) value+=Component(axes[a],row)*Component(proof.basis.axes[a],col);
            sample.rigidDelta.transform[row][col]=value;
          }
        const auto origin=TransformPoint(sample.rigidDelta,original[0]);
        const auto offset=Sub(current[0],origin);
        for (unsigned row=0; row<3; ++row) sample.rigidDelta.transform[row][3]=Component(offset,row);
        ValidatePlacement(sample.rigidDelta);
      }
      for (std::size_t v=0; v<current.size(); ++v)
        sample.maximumVertexError=(std::max)(sample.maximumVertexError,Length(Sub(TransformPoint(sample.rigidDelta,original[v]),current[v])));
    }
    if (!std::isfinite(sample.maximumVertexError) || sample.maximumVertexError>kTolerance)
      throw std::runtime_error("animated part failed all-vertex pose validation");
    result.push_back(std::move(sample));
  }
  return result;
}
}  // namespace rr2nw::physics
