#include "harness/register.hpp"
#include "workloads/memset/registry.hpp"
#include "workloads/memset/workload.hpp"

namespace {

using violet_bench::workloads::memset::Params;
using violet_bench::workloads::memset::Workload;
namespace reg = violet_bench::workloads::memset::registry;

const bool kRegistered = [] {
  // Custom arbitrary constants: size=777, align=128, padding=64, value=0xAA.
  violet_bench::harness::RegisterOne<Workload, reg::StdMemset,
                                     Params<777, 128, 64, 0xAA>>("StdMemset");
  violet_bench::harness::RegisterOne<Workload, reg::ByteLoop,
                                     Params<777, 128, 64, 0xAA>>("ByteLoop");

  // Standard 4 KiB case.
  violet_bench::harness::RegisterOne<Workload, reg::StdMemset,
                                     Params<4096, 64, 0, 0>>("StdMemset");
  violet_bench::harness::RegisterOne<Workload, reg::ByteLoop,
                                     Params<4096, 64, 0, 0>>("ByteLoop");
  return true;
}();

}  // namespace
